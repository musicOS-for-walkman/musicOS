/* remote_media.js - asynchronous remote media loader for the WASM demo.
 *
 * When window.__musicosMediaBase is set (via build-time config or ?media=URL),
 * preRun fetches only the lightweight metadata bundle:
 *   - manifest.json  (track path -> relative URL + size, cover URLs, DB URLs)
 *   - library.db     (prebuilt SQLite index -> /opt3/musicOS/data/library.db)
 *   - loudness.db    (optional precomputed LUFS cache)
 *   - cover.jpg      (small album covers -> /contents/Music/.../cover.jpg)
 *
 * Audio files themselves are NEVER downloaded during boot.  Instead, they are
 * fetched asynchronously via fetch() when a track is played or prefetched,
 * written into MEMFS, and managed under a 64 MiB LRU cache (browser HTTP cache
 * still keeps evicted tracks fast to reload).  If the remote manifest cannot
 * be fetched, boot falls back seamlessly to the preloaded synthetic demo.
 */
(function () {
  var MAX_CACHE_BYTES = 64 * 1024 * 1024;
  var DB_TARGET = '/opt3/musicOS/data/library.db';
  var LOUDNESS_TARGET = '/opt3/musicOS/data/loudness.db';

  var api = {
    active: false,
    base: '',
    tracks: Object.create(null),
    cached: Object.create(null),   /* path -> { size, used } */
    cachedBytes: 0,
    inflight: Object.create(null), /* path -> Promise<boolean> */
    waitingPath: null,
    activePath: null,
    prefetchInFlight: 0,
    useTick: 0
  };

  function normalizeBase(u) {
    if (!u || typeof u !== 'string') return '';
    u = u.trim();
    if (!u) return '';
    return u.charAt(u.length - 1) === '/' ? u : (u + '/');
  }

  function resolveUrl(base, rel) {
    if (!rel) return '';
    if (/^https?:\/\//i.test(rel)) return rel;
    /* Encode each path segment so spaces/Unicode work cleanly on R2/S3/HTTP. */
    var clean = rel.replace(/^\/+/, '');
    var encoded = clean.split('/').map(function (seg) {
      return encodeURIComponent(seg);
    }).join('/');
    return base + encoded;
  }

  function dirname(p) {
    var i = p.lastIndexOf('/');
    return i > 0 ? p.slice(0, i) : '/';
  }

  function writeMemfs(path, bytes) {
    var FS = Module.FS;
    var dir = dirname(path);
    try { FS.mkdirTree(dir); } catch (e) {}
    try { FS.unlink(path); } catch (e) {}
    FS.writeFile(path, bytes);
  }

  function rmTreeContents(dir) {
    var FS = Module.FS;
    var entries;
    try { entries = FS.readdir(dir); } catch (e) { return; }
    for (var i = 0; i < entries.length; i++) {
      var name = entries[i];
      if (name === '.' || name === '..') continue;
      var full = (dir === '/' ? '' : dir) + '/' + name;
      try {
        var st = FS.stat(full);
        if (FS.isDir(st.mode)) {
          rmTreeContents(full);
          FS.rmdir(full);
        } else {
          FS.unlink(full);
        }
      } catch (e) {}
    }
  }

  function fetchBytes(url, noCache) {
    var opts = { mode: 'cors', credentials: 'omit' };
    if (noCache) opts.cache = 'no-cache';
    return fetch(url, opts).then(function (resp) {
      if (!resp.ok) throw new Error('HTTP ' + resp.status + ' for ' + url);
      return resp.arrayBuffer();
    }).then(function (ab) {
      return new Uint8Array(ab);
    });
  }

  function evictIfNeeded(keepPath) {
    var FS = Module.FS;
    while (api.cachedBytes > MAX_CACHE_BYTES) {
      var keys = Object.keys(api.cached);
      if (keys.length <= 2) break;
      var oldest = null;
      var oldestTick = Infinity;
      for (var i = 0; i < keys.length; i++) {
        var k = keys[i];
        if (k === keepPath || k === api.waitingPath || k === api.activePath) continue;
        if (api.cached[k].used < oldestTick) {
          oldestTick = api.cached[k].used;
          oldest = k;
        }
      }
      if (!oldest) break;
      try { FS.unlink(oldest); } catch (e) {}
      api.cachedBytes -= api.cached[oldest].size;
      delete api.cached[oldest];
    }
  }

  function startDownload(path, isPrefetch) {
    if (api.cached[path]) {
      api.cached[path].used = ++api.useTick;
      return Promise.resolve(true);
    }
    if (api.inflight[path]) return api.inflight[path];
    var entry = api.tracks[path];
    if (!entry) return Promise.resolve(false);

    if (isPrefetch) api.prefetchInFlight++;
    var p = fetchBytes(entry.url, false).then(function (bytes) {
      writeMemfs(path, bytes);
      if (api.cached[path]) api.cachedBytes -= api.cached[path].size;
      api.cached[path] = { size: bytes.length, used: ++api.useTick };
      api.cachedBytes += bytes.length;
      evictIfNeeded(path);
      return true;
    }).catch(function (err) {
      console.warn('[remote-media] download failed:', path, err && err.message ? err.message : err);
      return false;
    }).finally(function () {
      delete api.inflight[path];
      if (isPrefetch && api.prefetchInFlight > 0) api.prefetchInFlight--;
    });

    api.inflight[path] = p;
    return p;
  }

  api.touch = function (path) {
    api.activePath = path;
    if (api.cached[path]) api.cached[path].used = ++api.useTick;
  };

  api.cancelWait = function () {
    api.waitingPath = null;
  };

  api.ensure = function (path) {
    if (!api.active) return 1;
    if (!api.tracks[path]) return 1; /* local SD or non-manifest path */
    if (api.cached[path]) {
      api.touch(path);
      return 1;
    }
    api.waitingPath = path;
    api.activePath = path;
    startDownload(path, false).then(function (ok) {
      if (api.waitingPath !== path) return;
      api.waitingPath = null;
      if (Module.ccall) {
        try {
          Module.ccall('web_media_on_ready', null, ['string', 'number'], [path, ok ? 1 : 0]);
        } catch (e) {
          console.error('[remote-media] web_media_on_ready failed:', e);
        }
      }
    });
    return 0;
  };

  api.prefetch = function (path) {
    if (!api.active || !path) return;
    if (!api.tracks[path] || api.cached[path] || api.inflight[path]) return;
    if (api.prefetchInFlight >= 2) return;
    startDownload(path, true);
  };

  function bootstrapRemote() {
    var base = normalizeBase(typeof window !== 'undefined' ? window.__musicosMediaBase : '');
    if (!base) return;
    api.base = base;

    Module.addRunDependency('remote-media');
    fetch(base + 'manifest.json', { mode: 'cors', credentials: 'omit', cache: 'no-cache' })
      .then(function (resp) {
        if (!resp.ok) throw new Error('manifest HTTP ' + resp.status);
        return resp.json();
      })
      .then(function (manifest) {
        if (!manifest || !manifest.db || !Array.isArray(manifest.tracks) || manifest.tracks.length === 0) {
          throw new Error('invalid remote media manifest');
        }
        var tasks = [];
        tasks.push(
          fetchBytes(resolveUrl(base, manifest.db), true).then(function (bytes) {
            writeMemfs(DB_TARGET, bytes);
          })
        );
        if (manifest.loudness_db) {
          tasks.push(
            fetchBytes(resolveUrl(base, manifest.loudness_db), true)
              .then(function (bytes) { writeMemfs(LOUDNESS_TARGET, bytes); })
              .catch(function (e) { console.warn('[remote-media] optional loudness.db skipped:', e.message); })
          );
        }
        return Promise.all(tasks).then(function () { return manifest; });
      })
      .then(function (manifest) {
        var covers = Array.isArray(manifest.covers) ? manifest.covers : [];
        var coverTasks = covers.map(function (c) {
          if (!c || !c.path || !c.url) return Promise.resolve();
          return fetchBytes(resolveUrl(base, c.url), false)
            .then(function (bytes) { writeMemfs(c.path, bytes); })
            .catch(function (e) { console.warn('[remote-media] cover skipped:', c.path, e.message); });
        });
        for (var i = 0; i < manifest.tracks.length; i++) {
          var t = manifest.tracks[i];
          if (!t || !t.path || !t.url) continue;
          api.tracks[t.path] = {
            url: resolveUrl(base, t.url),
            size: t.size || 0
          };
        }
        return Promise.all(coverTasks).then(function () {
          api.active = true;
          console.log('[remote-media] ready: ' + manifest.tracks.length + ' tracks from ' + base);
        });
      })
      .catch(function (err) {
        console.warn('[remote-media] falling back to bundled demo:', err && err.message ? err.message : err);
        api.active = false;
      })
      .finally(function () {
        Module.removeRunDependency('remote-media');
      });
  }

  /* Run after all runDependencies (including index.data) finish, right before
   * callMain(), so removing the bundled synthetic folder never races unpack. */
  var prevInit = Module.onRuntimeInitialized;
  Module.onRuntimeInitialized = function () {
    if (api.active) {
      rmTreeContents('/contents/Music/musicOS Demo');
      try { Module.FS.rmdir('/contents/Music/musicOS Demo'); } catch (e) {}
    }
    if (typeof prevInit === 'function') prevInit();
  };

  Module.musicosRemoteMedia = api;
  Module.preRun = Module.preRun || [];
  Module.preRun.push(bootstrapRemote);
})();
