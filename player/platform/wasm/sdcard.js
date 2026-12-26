/* sdcard.js - mount a local directory as the SD card (ADR-0059 WEB-08).
 *
 * The device keeps its music on /contents/Music (internal) and
 * /contents_ext/MUSIC (SD).  In the browser the SD slot is replaced by a
 * directory the user picks.  We do **not** copy it: a small custom Emscripten
 * filesystem (SD_FS below) exposes the picked tree as a read-only mount where
 *
 *   - the directory/metadata ops come from an in-memory index (no bytes read),
 *   - file contents are fetched **on demand**, one slice at a time.
 *
 * Emscripten's libc read() is synchronous, so the slice is fetched with a
 * synchronous XHR against a blob: URL (the `x-user-defined` charset keeps the
 * bytes intact).  A 32 KB slice costs ~1 ms, and playback only needs
 * 16-64 KB/s, so the main thread barely notices.  Sync XHR is deprecated; if a
 * browser ever removes it the fallback is to move the module into a worker
 * (see the ADR) — nothing else in the design changes.
 */
(function () {
  var SD_ROOT = '/contents_ext/MUSIC';
  var SLICE = 256 * 1024;          /* largest single sync fetch */
  var WINDOW = 256 * 1024;         /* read-ahead window per file */

  var state = { busy: false, files: 0, bytes: 0, mounted: false };
  var stats = { reads: 0, readBytes: 0, readMs: 0, opens: 0, lookups: 0, readdirs: 0, getattrs: 0 };

  function isZh() {
    return typeof window !== 'undefined' && window.__musicosLang === 'zh';
  }

  function report(text) {
    if (Module.musicosSDStatus) Module.musicosSDStatus(text, state);
  }

  function human(bytes) {
    if (bytes < 1024) return bytes + ' B';
    if (bytes < 1048576) return (bytes / 1024).toFixed(0) + ' KB';
    if (bytes < 1073741824) return (bytes / 1048576).toFixed(1) + ' MB';
    return (bytes / 1073741824).toFixed(2) + ' GB';
  }

  /* ------------------------------------------------------------------ */
  /* synchronous slice read                                              */
  /* ------------------------------------------------------------------ */

  function blobToBytes(blob) {
    var url = URL.createObjectURL(blob);
    try {
      var xhr = new XMLHttpRequest();
      xhr.open('GET', url, false);
      xhr.overrideMimeType('text/plain; charset=x-user-defined');
      xhr.send(null);
      var text = xhr.responseText;
      var out = new Uint8Array(text.length);
      for (var i = 0; i < text.length; i++) out[i] = text.charCodeAt(i) & 0xff;
      return out;
    } finally {
      URL.revokeObjectURL(url);
    }
  }

  /* One window per open file: the decoder asks for a few KB at a time, and a
   * sync XHR per read would cost a proxy round-trip through the worker. */
  var cache = { file: null, start: 0, bytes: null };

  function windowAt(file, position) {
    if (cache.file === file && cache.bytes &&
        position >= cache.start && position < cache.start + cache.bytes.length)
      return cache;
    var start = position - (position % WINDOW);
    var end = Math.min(start + WINDOW, file.size);
    var t0 = performance.now();
    var bytes = blobToBytes(file.slice(start, end));
    stats.readMs += performance.now() - t0;
    cache = { file: file, start: start, bytes: bytes };
    return cache;
  }

  function readFileSlice(file, position, length) {
    var end = Math.min(position + length, file.size);
    if (position >= file.size) return new Uint8Array(0);
    var part = end - position;
    if (part <= 0) return new Uint8Array(0);
    if (part <= SLICE) return blobToBytes(file.slice(position, end));
    return blobToBytes(file.slice(position, position + SLICE));
  }

  /* ------------------------------------------------------------------ */
  /* read-only filesystem over the picked tree                           */
  /* ------------------------------------------------------------------ */

  var DIR_MODE = 0o040755;
  var FILE_MODE = 0o100644;

  function makeNode(parent, name, mode) {
    var FS = Module.FS;
    var node = FS.createNode(parent, name, mode);
    node.node_ops = SD_FS.node_ops;
    node.stream_ops = SD_FS.stream_ops;
    node.timestamp = Date.now();
    return node;
  }

  var SD_FS = {
    mount: function (mount) {
      var opts = mount.opts || {};
      var entries = opts.tree || [];
      var root = makeNode(null, '/', DIR_MODE);
      root.contents = {};
      root.size = 4096;

      var dirs = { '': root };
      function dirFor(path) {
        if (dirs[path]) return dirs[path];
        var slash = path.lastIndexOf('/');
        var parent = dirFor(slash < 0 ? '' : path.slice(0, slash));
        var name = slash < 0 ? path : path.slice(slash + 1);
        var d = makeNode(parent, name, DIR_MODE);
        d.contents = {};
        d.size = 4096;
        parent.contents[name] = d;
        dirs[path] = d;
        return d;
      }

      for (var i = 0; i < entries.length; i++) {
        var e = entries[i];
        var parts = e.path.split('/');
        var name = parts.pop();
        var parent = dirFor(parts.join('/'));
        if (parent.contents[name]) continue;
        var f = makeNode(parent, name, FILE_MODE);
        f.size = e.file.size;
        f.contents = e.file;                 /* a File/Blob: the only reference */
        f.mtime = f.atime = f.ctime = e.file.lastModified || Date.now();
        parent.contents[name] = f;
      }
      state.mounted = true;
      return root;
    },

    node_ops: {
      getattr: function (node) {
        stats.getattrs++;
        var FS = Module.FS;
        var mode = FS.isDir(node.mode) ? DIR_MODE : FILE_MODE;
        return {
          dev: 1, ino: node.id, mode: mode, nlink: 1, uid: 0, gid: 0, rdev: 0,
          size: FS.isDir(node.mode) ? 4096 : (node.size || 0),
          /* Emscripten's writeStat() wants Date objects, not epoch millis. */
          atime: new Date(node.atime || node.timestamp),
          mtime: new Date(node.mtime || node.timestamp),
          ctime: new Date(node.ctime || node.timestamp), blksize: 4096,
          blocks: Math.ceil((node.size || 0) / 4096)
        };
      },
      setattr: function (node) { /* read-only */ },
      lookup: function (parent, name) {
        stats.lookups++;
        if (parent.contents[name]) return parent.contents[name];
        /* exFAT on the device is case-insensitive; MEMFS is not.  Fall back to a
         * case-folded match so /contents_ext/MUSIC/Album/Track.m4a resolves the
         * same way it does on hardware. */
        var want = (name.normalize ? name.normalize('NFC') : name).toLowerCase();
        for (var key in parent.contents) {
          var k = (key.normalize ? key.normalize('NFC') : key).toLowerCase();
          if (k === want) return parent.contents[key];
        }
        var FS = Module.FS;
        throw new FS.ErrnoError(44); /* ENOENT */
      },
      mknod: function () { var FS = Module.FS; throw new FS.ErrnoError(1); }, /* EPERM */
      rename: function () { var FS = Module.FS; throw new FS.ErrnoError(1); },
      unlink: function () { var FS = Module.FS; throw new FS.ErrnoError(1); },
      rmdir: function () { var FS = Module.FS; throw new FS.ErrnoError(1); },
      readdir: function (node) {
        stats.readdirs++;
        var names = ['.', '..'];
        for (var n in node.contents) names.push(n);
        return names;
      },
      symlink: function () { var FS = Module.FS; throw new FS.ErrnoError(1); }
    },

    stream_ops: {
      open: function () { /* nothing to allocate: the File is the content */ },
      close: function () {},
      read: function (stream, buffer, offset, length, position) {
        var node = stream.node;
        var file = node.contents;
        var pos = position;
        if (pos === null || pos === undefined) pos = stream.position;
        if (!file || pos >= file.size) return 0;
        var win = windowAt(file, pos);
        var rel = pos - win.start;
        var avail = Math.min(length, win.bytes.length - rel);
        var bytes = win.bytes.subarray(rel, rel + avail);
        stats.reads++;
        stats.readBytes += bytes.length;
        if (bytes.length > length) bytes = bytes.subarray(0, length);
        buffer.set(bytes, offset);
        return bytes.length;
      },
      llseek: function (stream, offset, whence) {
        var pos = offset;
        if (whence === 1) pos += stream.position;
        else if (whence === 2) pos += stream.node.size;
        if (pos < 0) { var FS = Module.FS; throw new FS.ErrnoError(29); } /* EINVAL */
        return pos;
      }
    }
  };

  /* ------------------------------------------------------------------ */
  /* mount / unmount                                                     */
  /* ------------------------------------------------------------------ */

  function ensureRoot() {
    var FS = Module.FS;
    var parts = SD_ROOT.split('/').filter(Boolean);
    var cur = '';
    for (var i = 0; i < parts.length; i++) {
      cur += '/' + parts[i];
      try { FS.mkdir(cur); } catch (e) { /* exists */ }
    }
    /* An empty mount point is required; drop the contents a previous mount left. */
    try {
      if (FS.readdir(SD_ROOT).length > 2) {
        FS.unmount(SD_ROOT);
        FS.mkdirTree(SD_ROOT);
      }
    } catch (e) { /* not mounted */ }
  }

  function mountTree(entries) {
    var FS = Module.FS;
    ensureRoot();
    state.files = entries.length;
    state.bytes = 0;
    for (var i = 0; i < entries.length; i++) state.bytes += entries[i].file.size;
    FS.mount(SD_FS, { tree: entries }, SD_ROOT);
    state.mounted = true;
    /* Re-index so the new tracks get library entries (the files page plays
     * through library_find_path, and the library pages need the rows). */
    try {
      if (Module.ccall) Module.ccall('web_sd_rescan', 'number', [], []);
    } catch (e) { console.error('[sdcard] rescan failed: ' + (e && e.message) + '\n' + (e && e.stack)); }
    report(isZh()
      ? ('SD 卡已挂载 · ' + state.files + ' 个文件 · ' + human(state.bytes))
      : ('Mounted · ' + state.files + ' files · ' + human(state.bytes)));
    console.log('[sdcard] mounted ' + SD_ROOT + ': ' + state.files + ' files, ' +
                human(state.bytes) + ' (lazy, on-demand reads)');
  }

  /* macOS hands out NFD names; the device stores NFC.  Normalise so the same
   * album shows up as one directory either way. */
  function nfc(path) {
    return path.split('/').map(function (p) {
      return p.normalize ? p.normalize('NFC') : p;
    }).join('/');
  }

  function fromFileList(files) {
    var out = [];
    for (var i = 0; i < files.length; i++) {
      var f = files[i];
      var rel = f.webkitRelativePath || f.name;
      var slash = rel.indexOf('/');
      /* Strip the picked root folder: its contents mount at /contents_ext/MUSIC. */
      var path = slash >= 0 ? rel.slice(slash + 1) : rel;
      if (!path || /(^|\/)\./.test(path)) continue;   /* hidden files */
      out.push({ path: nfc(path), file: f });
    }
    return out;
  }

  async function fromHandle(dir) {
    var out = [];
    await (async function walk(h, prefix) {
      for await (var it of h.entries()) {
        var name = it[0], child = it[1];
        var path = prefix ? prefix + '/' + name : name;
        if (child.kind === 'directory') { await walk(child, path); continue; }
        try { out.push({ path: nfc(path), file: await child.getFile() }); }
        catch (e) { console.warn('[sdcard] cannot stat ' + path, e); }
      }
    })(dir, '');
    return out;
  }

  /* ---- handle persistence (reload keeps the SD card) ------------------ */

  function idb() {
    return new Promise(function (resolve, reject) {
      var req = indexedDB.open('musicos', 1);
      req.onupgradeneeded = function () { req.result.createObjectStore('handles'); };
      req.onsuccess = function () { resolve(req.result); };
      req.onerror = function () { reject(req.error); };
    });
  }

  function remember(handle) {
    return idb().then(function (db) {
      return new Promise(function (resolve, reject) {
        var tx = db.transaction('handles', 'readwrite');
        tx.objectStore('handles').put(handle, 'sd');
        tx.oncomplete = resolve; tx.onerror = function () { reject(tx.error); };
      });
    }).catch(function (e) { console.warn('[sdcard] cannot persist handle', e); });
  }

  function recall() {
    return idb().then(function (db) {
      return new Promise(function (resolve) {
        var tx = db.transaction('handles', 'readonly');
        var req = tx.objectStore('handles').get('sd');
        req.onsuccess = function () { resolve(req.result || null); };
        req.onerror = function () { resolve(null); };
      });
    }).catch(function () { return null; });
  }

  var pendingHandle = null;

  /* Called once after boot: mount the previous directory when the browser still
   * grants read access, otherwise remember it for a one-click restore. */
  Module.musicosSDRestore = async function () {
    var h = await recall();
    if (!h) return null;
    try {
      var perm = h.queryPermission ? await h.queryPermission({ mode: 'read' }) : 'granted';
      if (perm === 'granted') { await Module.musicosMountHandle(h); return 'restored'; }
    } catch (e) { /* handle is stale */ }
    pendingHandle = h;
    return 'needs-permission';
  };

  Module.musicosSDResumePending = async function () {
    if (!pendingHandle) return false;
    try {
      var perm = pendingHandle.requestPermission
        ? await pendingHandle.requestPermission({ mode: 'read' }) : 'granted';
      if (perm !== 'granted') {
        report(isZh() ? '没有目录读取权限' : 'Read permission denied');
        return false;
      }
      await Module.musicosMountHandle(pendingHandle);
      pendingHandle = null;
      return true;
    } catch (e) {
      report((isZh() ? '恢复失败：' : 'Restore failed: ') + e.message);
      return false;
    }
  };

  Module.musicosMountFolder = function (files) {
    if (state.busy || !Module.FS) return;
    state.busy = true;
    try { mountTree(fromFileList(files)); }
    catch (e) {
      console.error('[sdcard] mount failed', e);
      report((isZh() ? '挂载失败：' : 'Mount failed: ') + e.message);
    }
    state.busy = false;
  };

  Module.musicosMountHandle = async function (dir) {
    if (state.busy || !Module.FS) return;
    state.busy = true;
    report(isZh() ? '正在读取目录…' : 'Reading folder…');
    try {
      var entries = await fromHandle(dir);
      if (!entries.length) report(isZh() ? '目录里没有文件' : 'No files in folder');
      else { mountTree(entries); remember(dir); }
    } catch (e) {
      console.error('[sdcard] mount failed', e);
      report((isZh() ? '挂载失败：' : 'Mount failed: ') + e.message);
    }
    state.busy = false;
  };

  Module.musicosSDSnapshot = function () { return JSON.stringify(state); };
  Module.musicosSDStats = function () { return JSON.stringify(stats); };
})();
