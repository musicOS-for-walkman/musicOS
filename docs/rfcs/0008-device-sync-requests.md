# RFC-0008: Sync Requests from the Device

- **Status**: Draft (implemented on the player side; no released sync app supports it yet; no sync has been run on a real device)
- **Date**: 2026-12-29
- **Scope**: `webd/`, `player/daemon/web/`, `player/daemon/rpc/`, `player/sdk/` (MIT), `player/frontends/lvgl/settings/`

## 1. Context

A sync app on a computer can pair with the player and copy music over Wi-Fi, but only the computer can start it. This adds **Sync Now** to Settings > Web & Sync: the user picks a paired app, and that app runs its usual sync.

## 2. Direction of the connection

The player never connects out. A paired app keeps one HTTP request open, and pressing Sync answers it.

A callback to the computer was rejected. It would need a listening port, a firewall exception and a second approval on the computer, would break when addresses change, and would let a paired app point the player at any address.

The button grants nothing. The app still needs its own token and scopes for each file operation, and decides by its own rules what to copy and what to ask first.

## 3. HTTP contract for sync apps

Both calls need an agent token (`Authorization: Bearer wmk_...`) with the `write` scope. Browser sessions get 403 `agent_required`.

### `POST /api/v1/sync/requests/wait`

```json
{ "name": "Desktop Sync (Studio)", "timeout_s": 25 }
```

- `name` (optional, cut to 63 bytes): shown on the player. Include the computer's name. Without it, the name the app was paired under is shown.
- `timeout_s` (optional): 1 to 50, default 25. Let the client's own timeout be longer.
- Answers 200 with `{"request": null}` when nothing was pressed, or `{"request": {"id": "..."}}`. Then call it again at once: an app counts as connected during a wait and for 5 seconds after.
- The first wait puts the app on the player's list. It stays there after it disconnects, until its access is revoked. An expired approval is shown as such.
- On a connection error, wait before the next try, and longer each time (for example 5 s up to 60 s). The service stops whenever the player sleeps or leaves Wi-Fi.
- 401 means that the app has to pair again. 404 means that this musicOS has no such feature: do not ask again until the next connection.

### `POST /api/v1/sync/requests/{id}`

```json
{ "state": "syncing", "done": 12, "total": 40, "message": "" }
```

| `state` | Meaning |
|---|---|
| `syncing` | Working. `done` / `total` (optional) are shown as progress |
| `confirm` | The app is asking something on the computer |
| `done` | Finished, also when there was nothing to copy |
| `failed` | Not finished. `message` says why |

- `message` (optional, plain text, cut to 95 bytes) is shown as it is. Do not put paths or account names in it.
- **Report `syncing` at once** when a request arrives. Until then the same request is handed out again, and after 60 seconds it ends as unanswered.
- Then report about every 2 to 30 seconds. Any other authenticated call also counts as a sign of life. After 300 seconds of silence the request ends as lost.
- `confirm` may last 10 minutes.
- **410 `request_ended`: stop the sync.** The user cancelled it on the player, or it timed out. Finish or cancel the current upload, close the sync session and send no more reports.
- After `done` or `failed`, wait again.

There is one request at a time for all apps. While it runs, the player stays awake.

### What an app should ask first

The user is holding the player, not sitting at the computer. An app should go ahead by itself only if the sync adds files, and use `confirm` before it removes or replaces anything, and before the first sync with a player.

## 4. Inside the player

- `musicos-webd` owns the list and the request. The list is saved in `sync_hosts.json` (0600; id, name and times, no secrets).
- `web.sync_hosts` (webd to musicosd) replaces the state shown by `web.get` as `sync_hosts` and `sync_request`. It is sent when something changes, at most once a second, and again after a reconnect.
- `web.sync_request` (UI to musicosd) becomes the event `web.sync_request`, which only webd acts on. The `webd` role cannot call the method, so the service cannot press the button itself.
- `sync_request.state` is empty, `waiting`, or one of the states above. For `failed`, `reason` is `no_answer`, `lost`, `storage`, `cancelled`, `revoked` or `app`.
- Revoke All also empties the list. USB storage mode or removing the card ends a request with `storage`.
- While a request is active, webd renews the existing `web.lease`.

## 5. Not covered

- Starting an app that is not running, or waking a computer that sleeps.
- The power cost of a waiting connection. To be measured on a device.
