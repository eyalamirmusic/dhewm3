// What the web build keeps between visits, in the browser's IndexedDB. A
// page's file system is otherwise in memory and gone on a reload.
//
// The settings: fs_savepath (/home/web_user/dhewm3, sys/web/web_main.cpp),
// where the engine writes its config, its machine spec and the savegames, is
// an IDBFS mount. It is read back before main() runs (a preRun holding a run
// dependency), so the engine starts with the config it wrote last time, and it
// is saved shortly after the engine writes or removes a file there
// (dhewm3_storage_save_soon, called by sys/web/web_main.cpp's
// Sys_SaveFilesSoon) and when the page is hidden. Not IDBFS's own autoPersist:
// that starts a save while the read-back is still filling the mount, and a
// save of a half-filled mount deletes what it has not reached yet.
//
// The demo: the demo00.pk4 sys/eacp/DemoData.cpp unpacks from the installer
// it streams, once the installer has passed its size and gzip checks, is
// stored in a database of its own ("dhewm3-demo") in 16 MB pieces, each with
// its SHA-256, and a record of the version, size and hashes written last - so
// a store that broke off has no record and is never read. The same preRun puts
// it back in the in-memory file system before main(), every piece held to its
// hash first; DemoData then finds it there and downloads nothing. Anything
// wrong with it (a piece missing, short or changed, a version DemoData does not
// expect) and it is dropped and downloaded again.
//
// ?clearCache=1 drops the stored demo before anything is read, and
// ?clearCache=all the settings and savegames too; the parameter is then taken
// out of the address, so a reload does not do it again. The deletion starts at
// once, before the settings are mounted and read back, so nothing of the old
// config reaches this visit. The page's "delete all stored data" link
// (index.html) reloads with clearCache=all and gameData=forget, and first sets
// Module.dhewm3NoSave, which stops the page it leaves from saving the settings
// it has in memory back on its way out.
//
// The player's own Doom 3, when the page chose it (sys/web/GameData.js, which
// keeps it in the Origin Private File System): the same preRun waits for that
// choice (Module.dhewm3GameData, a promise) and then writes its paks to
// /dhewm3/base/ instead of reading the demo back.
//
// The page can follow along through Module.dhewm3DemoStatus(kind, detail):
// 'cache-load' (fraction), 'cache-hit', 'cache-saved', 'cache-error' (message),
// 'gamedata-load' (fraction).

addToLibrary({
  $Dhewm3Storage__deps: ['$FS', '$IDBFS', '$addOnPreRun', '$addRunDependency', '$removeRunDependency'],
  $Dhewm3Storage__postset: 'addOnPreRun(Dhewm3Storage.preRun);',
  $Dhewm3Storage: {
    settingsPath: '/home/web_user/dhewm3',
    demoDatabase: 'dhewm3-demo',
    chunkSize: 16 << 20,

    // The demo put back from storage this visit: {path, version}, or null.
    loadedDemo: null,

    saving: false,
    saveAgain: false,
    saveTimer: 0,

    notify(kind, detail) {
      try {
        if (typeof Module['dhewm3DemoStatus'] === 'function') Module['dhewm3DemoStatus'](kind, detail);
      } catch (e) {}
    },

    describe(error) {
      if (!error) return 'unknown error';
      if (error.name === 'QuotaExceededError') return 'the browser has no room for it';
      return error.message || String(error);
    },

    request(req) {
      return new Promise((resolve, reject) => {
        req.onsuccess = () => resolve(req.result);
        req.onerror = event => {
          event.preventDefault();
          reject(req.error);
        };
      });
    },

    openDemo() {
      const req = indexedDB.open(Dhewm3Storage.demoDatabase, 1);
      req.onupgradeneeded = () => req.result.createObjectStore('demo');
      return Dhewm3Storage.request(req);
    },

    // One request in a transaction of its own, resolved once that transaction
    // has committed (so a put is on disk, not just queued).
    demoRequest(db, mode, makeRequest) {
      return new Promise((resolve, reject) => {
        const transaction = db.transaction('demo', mode);
        let result;
        const req = makeRequest(transaction.objectStore('demo'));
        req.onsuccess = () => { result = req.result; };
        transaction.oncomplete = () => resolve(result);
        transaction.onabort = transaction.onerror = event => {
          event.preventDefault();
          reject(transaction.error || req.error);
        };
      });
    },

    async hash(bytes) {
      const digest = new Uint8Array(await crypto.subtle.digest('SHA-256', bytes));
      return Array.from(digest, b => b.toString(16).padStart(2, '0')).join('');
    },

    async dropDemo() {
      try {
        const db = await Dhewm3Storage.openDemo();
        await Dhewm3Storage.demoRequest(db, 'readwrite', store => store.clear());
        db.close();
      } catch (e) {}
    },

    async clear(what) {
      const databases = [Dhewm3Storage.demoDatabase];
      if (what === 'all') databases.push(Dhewm3Storage.settingsPath);
      for (const name of databases) {
        try {
          // Blocked by the game open in another tab: it goes once that closes,
          // and this start does not wait for that.
          const req = indexedDB.deleteDatabase(name);
          await new Promise((resolve, reject) => {
            Dhewm3Storage.request(req).then(resolve, reject);
            req.onblocked = resolve;
          });
        } catch (e) {
          console.warn(`dhewm3: could not delete the stored ${name}: ${Dhewm3Storage.describe(e)}`);
        }
      }
      console.log(`dhewm3: deleted the stored ${what === 'all' ? 'demo, settings and savegames' : 'demo'}`);
    },

    async loadSettings() {
      FS.mkdirTree(Dhewm3Storage.settingsPath);
      FS.mount(IDBFS, {}, Dhewm3Storage.settingsPath);
      await new Promise(resolve => FS.syncfs(true, error => {
        if (error) console.warn('dhewm3: could not read the stored settings: ' + Dhewm3Storage.describe(error));
        resolve();
      }));
    },

    async loadDemo() {
      let db;
      try {
        db = await Dhewm3Storage.openDemo();
      } catch (e) {
        return;
      }

      try {
        const meta = await Dhewm3Storage.demoRequest(db, 'readonly', store => store.get('meta'));
        if (!meta) return;

        const count = meta.hashes.length;
        if (count !== Math.ceil(meta.size / meta.chunkSize)) throw new Error('its record is damaged');
        const data = new Uint8Array(meta.size);
        for (let i = 0; i < count; ++i) {
          const offset = i * meta.chunkSize;
          const expected = Math.min(meta.chunkSize, meta.size - offset);
          const chunk = await Dhewm3Storage.demoRequest(db, 'readonly', store => store.get(i));
          if (!(chunk instanceof ArrayBuffer) || chunk.byteLength !== expected)
            throw new Error(`piece ${i} of ${count} is missing or the wrong size`);
          if (await Dhewm3Storage.hash(chunk) !== meta.hashes[i])
            throw new Error(`piece ${i} of ${count} does not match its checksum`);
          data.set(new Uint8Array(chunk), offset);
          Dhewm3Storage.notify('cache-load', (i + 1) / count);
        }

        FS.mkdirTree(meta.path.substring(0, meta.path.lastIndexOf('/')));
        FS.writeFile(meta.path, data, {canOwn: true});
        Dhewm3Storage.loadedDemo = {path: meta.path, version: meta.version};
        console.log(`dhewm3: the Doom 3 demo was read from this browser's storage (${meta.size} bytes)`);
        Dhewm3Storage.notify('cache-hit');
      } catch (e) {
        console.warn(`dhewm3: the stored Doom 3 demo is no good (${Dhewm3Storage.describe(e)}); downloading it again`);
        try {
          await Dhewm3Storage.demoRequest(db, 'readwrite', store => store.clear());
        } catch (e2) {}
      } finally {
        db.close();
      }
    },

    // The player's own Doom 3 (sys/web/GameData.js): each pak read whole -
    // from the browser's private file storage, or from the files picked this
    // visit - and written to /dhewm3/base/, the engine's fs_basepath, which
    // keeps the buffer rather than copying it. sys/eacp/DemoData.cpp finds
    // base/*.pk4 there and downloads no demo.
    fullGamePath: '/dhewm3/base',

    async loadFullGame(files) {
      FS.mkdirTree(Dhewm3Storage.fullGamePath);
      const total = files.reduce((sum, f) => sum + f.size, 0);
      let done = 0;
      Dhewm3Storage.notify('gamedata-load', 0);
      for (const {name, file} of files) {
        const buffer = await file.arrayBuffer();
        FS.writeFile(Dhewm3Storage.fullGamePath + '/' + name, new Uint8Array(buffer), {canOwn: true});
        done += buffer.byteLength;
        Dhewm3Storage.notify('gamedata-load', total ? done / total : 1);
      }
      console.log(`dhewm3: your Doom 3 files are in ${Dhewm3Storage.fullGamePath} (${files.length} paks, ${total} bytes)`);
    },

    preRun() {
      addRunDependency('dhewm3-storage');

      let clear = null;
      try {
        const url = new URL(location.href);
        clear = url.searchParams.get('clearCache');
        if (clear !== null) {
          url.searchParams.delete('clearCache');
          history.replaceState(history.state, '', url.href);
        }
      } catch (e) {}

      // What to play: the page decides (sys/web/GameData.js, maybe asking the
      // player first) and hands over the answer as a promise. The engine does
      // not start before it is in.
      addRunDependency('dhewm3-gamedata');
      const choice = Promise.resolve(Module['dhewm3GameData'] || {kind: 'demo'})
        .catch(() => ({kind: 'demo'}));

      // The deletion asked for starts now, not once the choice is in: the
      // parameter is already out of the address, so a reload while the
      // chooser waits must not find it undone. The settings are mounted only
      // after it.
      const cleared = clear !== null && typeof indexedDB !== 'undefined'
        ? Dhewm3Storage.clear(clear) : Promise.resolve();

      const run = async () => {
        await cleared;
        const gameData = await choice;
        if (gameData.kind === 'full') {
          // The demo is not read back when the player's own Doom 3 is played:
          // half a gigabyte of memory for nothing.
          const settings = typeof indexedDB !== 'undefined' ? Dhewm3Storage.loadSettings() : Promise.resolve();
          await Promise.all([settings, Dhewm3Storage.loadFullGame(gameData.files)]);
          return;
        }
        if (typeof indexedDB === 'undefined') return;
        await Promise.all([Dhewm3Storage.loadSettings(), Dhewm3Storage.loadDemo()]);
      };

      run().catch(e => console.warn('dhewm3: browser storage: ' + Dhewm3Storage.describe(e)))
           .finally(() => {
             removeRunDependency('dhewm3-gamedata');
             removeRunDependency('dhewm3-storage');
           });

      // The last chance to save, though one the browser may not wait for:
      // the saves after each write are what is counted on.
      document.addEventListener('visibilitychange', () => {
        if (document.visibilityState === 'hidden') Dhewm3Storage.save();
      });
      addEventListener('pagehide', () => Dhewm3Storage.save());
    },

    // One save at a time; one asked for while another runs follows it. None
    // once the page has asked for the stored data to be deleted
    // (Module.dhewm3NoSave, set by index.html before it reloads with
    // clearCache=all): the settings in memory would otherwise be written back.
    save() {
      clearTimeout(Dhewm3Storage.saveTimer);
      Dhewm3Storage.saveTimer = 0;
      if (typeof indexedDB === 'undefined' || Module['dhewm3NoSave']) return;
      if (Dhewm3Storage.saving) {
        Dhewm3Storage.saveAgain = true;
        return;
      }
      Dhewm3Storage.saving = true;
      FS.syncfs(false, error => {
        Dhewm3Storage.saving = false;
        if (error) console.warn('dhewm3: could not store the settings: ' + Dhewm3Storage.describe(error));
        if (Dhewm3Storage.saveAgain) {
          Dhewm3Storage.saveAgain = false;
          Dhewm3Storage.save();
        }
      });
    },

    async storeDemo(path, version) {
      const node = FS.lookupPath(path).node;
      const data = node.contents.subarray(0, node.usedBytes);
      const chunkSize = Dhewm3Storage.chunkSize;

      try {
        navigator.storage?.persist?.().catch(() => {});
        const estimate = await navigator.storage?.estimate?.();
        if (estimate && estimate.quota - estimate.usage < data.length + (64 << 20))
          throw new DOMException('not enough room', 'QuotaExceededError');
      } catch (e) {
        if (e.name === 'QuotaExceededError') throw e;
      }

      const db = await Dhewm3Storage.openDemo();
      try {
        // The record goes first and comes back last, so what is read is
        // always a whole store.
        await Dhewm3Storage.demoRequest(db, 'readwrite', store => store.clear());
        const hashes = [];
        for (let offset = 0, i = 0; offset < data.length; offset += chunkSize, ++i) {
          const chunk = data.slice(offset, Math.min(offset + chunkSize, data.length)).buffer;
          hashes.push(await Dhewm3Storage.hash(chunk));
          await Dhewm3Storage.demoRequest(db, 'readwrite', store => store.put(chunk, i));
        }
        await Dhewm3Storage.demoRequest(db, 'readwrite', store =>
            store.put({path, version, size: data.length, chunkSize, hashes}, 'meta'));
      } catch (e) {
        try {
          await Dhewm3Storage.demoRequest(db, 'readwrite', store => store.clear());
        } catch (e2) {}
        throw e;
      } finally {
        db.close();
      }
    },
  },

  dhewm3_storage_save_soon__deps: ['$Dhewm3Storage'],
  dhewm3_storage_save_soon: () => {
    // After the frame, so a config and a savegame's three files go together.
    if (!Dhewm3Storage.saveTimer)
      Dhewm3Storage.saveTimer = setTimeout(() => Dhewm3Storage.save(), 200);
  },

  // Whether a demo put back from storage this visit is the one DemoData wants.
  // One that is not is dropped from storage, and DemoData removes the file.
  dhewm3_demo_cache_matches__deps: ['$Dhewm3Storage', '$UTF8ToString'],
  dhewm3_demo_cache_matches: (pathPtr, versionPtr) => {
    const loaded = Dhewm3Storage.loadedDemo;
    if (loaded && loaded.path === UTF8ToString(pathPtr) && loaded.version === UTF8ToString(versionPtr))
      return 1;
    if (loaded) {
      console.log('dhewm3: the stored Doom 3 demo is of another version; downloading it again');
      Dhewm3Storage.loadedDemo = null;
      Dhewm3Storage.dropDemo();
    }
    return 0;
  },

  dhewm3_demo_cache_store__deps: ['$Dhewm3Storage', '$UTF8ToString'],
  dhewm3_demo_cache_store: (pathPtr, versionPtr) => {
    const path = UTF8ToString(pathPtr);
    const version = UTF8ToString(versionPtr);
    if (typeof indexedDB === 'undefined') return;
    Dhewm3Storage.storeDemo(path, version).then(() => {
      console.log('dhewm3: the Doom 3 demo is stored in this browser for the next visit');
      Dhewm3Storage.notify('cache-saved');
    }, error => {
      const reason = Dhewm3Storage.describe(error);
      console.warn('dhewm3: could not store the Doom 3 demo in this browser: ' + reason);
      Dhewm3Storage.notify('cache-error', reason);
    });
  },
});
