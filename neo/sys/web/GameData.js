// Which game data the page starts the engine on: the free Doom 3 demo, or the
// player's own copy of Doom 3. A page script (index.html loads it), not an
// Emscripten library: the choice is made before the engine runs, and handed
// to it as a promise, Module.dhewm3GameData, which sys/web/Storage.js waits
// for in its preRun (a 'dhewm3-gamedata' run dependency) and then puts the
// chosen data in the in-memory file system.
//
// The engine reads pk4s with fopen/fseek/read, so they have to be in a
// synchronous file system, which in a page is the in-memory one: the player's
// base/pak000.pk4 - pak008.pk4 are written to /dhewm3/base/ (the engine's
// fs_basepath, sys/web/web_main.cpp) before main(), where
// sys/eacp/DemoData.cpp finds them and so downloads no demo.
//
// Between visits they are kept in the Origin Private File System (OPFS): each
// picked File is copied there by a small inline worker through
// createSyncAccessHandle (the one OPFS write every browser has, Safari
// included), with a manifest written last - so a copy that broke off has no
// manifest and is never used. Where there is no OPFS (some private modes) or
// no room, the picked files are used for this visit only.
//
// What decides, in order:
//   ?gameData=forget  the stored Doom 3 files are deleted, then the chooser
//                     (with ?clearCache=all, what index.html's "delete all
//                     stored data" link reloads with, sys/web/Storage.js then
//                     deletes the demo, the settings and the savegames too)
//   ?gameData=demo    the demo, remembered as the choice
//   ?gameData=choose  the chooser (what "Use my Doom 3 files..." in the game's
//                     menus reloads the page with, sys/web/web_main.cpp)
//   the demo chosen last time: the demo (a stored Doom 3 stays stored, and
//                     "Use my Doom 3 files..." in the chooser takes it up again)
//   a complete stored copy of Doom 3 (not on a phone or tablet)
//   a stored demo (a visit from before there was a choice): the demo
//   otherwise (a first visit): the chooser
// The parameter is taken out of the address, so a reload does not repeat it.
//
// Only the base game: the web build has no Resurrection of Evil, so a d3xp/
// folder is ignored. Phones and tablets are not offered the full game at all:
// 1.5 GB in memory is far beyond what their browsers allow a page.

(() => {
    'use strict';

    const choiceKey = 'dhewm3.gameData';
    const directoryName = 'dhewm3-gamedata';
    const manifestName = 'manifest.json';
    const paks = Array.from({length: 9}, (_, i) => 'pak00' + i + '.pk4');
    const discPaks = 5; // pak000-004 came on the discs, 005-008 with the 1.3.1 patch
    const needed = 1.5 * 1024 * 1024 * 1024; // what the full game asks of storage and memory

    const gigabytes = bytes => (bytes / (1024 * 1024 * 1024)).toFixed(2) + ' GB';
    const megabytes = bytes => (bytes / (1024 * 1024)).toFixed(0) + ' MB';

    const remember = value => {
        try {
            if (value) localStorage.setItem(choiceKey, value);
            else localStorage.removeItem(choiceKey);
        } catch (e) {}
    };
    const remembered = () => {
        try {
            return localStorage.getItem(choiceKey);
        } catch (e) {
            return null;
        }
    };

    const hasOpfs = () => !!(navigator.storage && typeof navigator.storage.getDirectory === 'function');

    const openDirectory = async create => {
        const root = await navigator.storage.getDirectory();
        return root.getDirectoryHandle(directoryName, {create});
    };

    // ---- what is stored ------------------------------------------------------

    // The stored copy, if it is whole: every pak the manifest lists, at its
    // size. Files from OPFS (snapshots, read later by Storage.js), or null.
    const loadStored = async () => {
        if (!hasOpfs()) return null;
        try {
            const directory = await openDirectory(false);
            const manifestFile = await (await directory.getFileHandle(manifestName)).getFile();
            const manifest = JSON.parse(await manifestFile.text());
            if (manifest.version !== 1 || !Array.isArray(manifest.files)) return null;
            const files = [];
            for (const entry of manifest.files) {
                const file = await (await directory.getFileHandle(entry.name)).getFile();
                if (file.size !== entry.size) throw new Error(entry.name + ' is ' + file.size + ' bytes, not ' + entry.size);
                files.push({name: entry.name, size: file.size, file});
            }
            if (paks.some(name => !files.find(f => f.name === name))) throw new Error('a pak is missing');
            return files;
        } catch (e) {
            if (e && e.name !== 'NotFoundError')
                console.warn('dhewm3: the stored Doom 3 files are no good (' + (e.message || e) + ')');
            return null;
        }
    };

    const forget = async () => {
        remember(null);
        if (!hasOpfs()) return;
        try {
            const root = await navigator.storage.getDirectory();
            await root.removeEntry(directoryName, {recursive: true});
            console.log('dhewm3: deleted the stored Doom 3 files');
        } catch (e) {
            if (e && e.name !== 'NotFoundError')
                console.warn('dhewm3: could not delete the stored Doom 3 files: ' + (e.message || e));
        }
    };

    // Whether the demo is kept in this browser (sys/web/Storage.js's database).
    const demoStored = async () => {
        if (typeof indexedDB === 'undefined') return false;
        try {
            if (typeof indexedDB.databases === 'function') {
                const databases = await indexedDB.databases();
                if (!databases.some(db => db.name === 'dhewm3-demo')) return false;
            }
            const db = await new Promise((resolve, reject) => {
                const req = indexedDB.open('dhewm3-demo', 1);
                req.onupgradeneeded = () => req.result.createObjectStore('demo');
                req.onsuccess = () => resolve(req.result);
                req.onerror = () => reject(req.error);
            });
            try {
                return await new Promise(resolve => {
                    const req = db.transaction('demo', 'readonly').objectStore('demo').get('meta');
                    req.onsuccess = () => resolve(!!req.result);
                    req.onerror = () => resolve(false);
                });
            } finally {
                db.close();
            }
        } catch (e) {
            return false;
        }
    };

    // ---- checking what was picked -------------------------------------------

    // A zip's end of central directory record: in the last 64 KB (and 22
    // bytes) of the file, whatever comment follows it. A pk4 without one is
    // cut short or not a pk4.
    const isZip = async file => {
        const tail = Math.min(file.size, 65536 + 22);
        const bytes = new Uint8Array(await file.slice(file.size - tail).arrayBuffer());
        for (let i = bytes.length - 22; i >= 0; --i)
            if (bytes[i] === 0x50 && bytes[i + 1] === 0x4b && bytes[i + 2] === 0x05 && bytes[i + 3] === 0x06)
                return true;
        return false;
    };

    // `picked` is [{file, path}], path being where it sat in what was picked
    // ('' for loose files). Keeps base/pakNNN.pk4, matched case-insensitively,
    // and ignores everything else - d3xp/ among it.
    const check = async picked => {
        const found = new Map();
        for (const {file, path} of picked) {
            const parts = (path || file.name).replace(/\\/g, '/').toLowerCase().split('/').filter(Boolean);
            const name = parts[parts.length - 1] || file.name.toLowerCase();
            if (!paks.includes(name)) continue;
            if (parts.length > 1 && parts[parts.length - 2] !== 'base') continue;
            if (!found.has(name)) found.set(name, file);
        }

        const missing = paks.filter(name => !found.has(name));
        if (missing.length === paks.length)
            return {problem: 'No base/pak000.pk4 - pak008.pk4 in what was picked. Choose the Doom 3 ' +
                             'folder (the one with base in it), its base folder, or the nine pk4 files.'};
        if (missing.length === paks.length - discPaks && paks.slice(0, discPaks).every(name => found.has(name)))
            return {problem: 'Only pak000-pak004 are there: the 1.3.1 patch is needed (it adds pak005-pak008).'};
        if (missing.length)
            return {problem: 'Missing from base: ' + missing.join(', ') + '. The copy is incomplete.'};

        const files = [];
        for (const name of paks) {
            const file = found.get(name);
            if (file.size === 0) return {problem: name + ' is empty: the copy is incomplete.'};
            if (!await isZip(file)) return {problem: name + ' is not a whole pk4 (no zip directory at its end).'};
            files.push({name, size: file.size, file});
        }
        return {files};
    };

    // Every file under the dropped items, with its path in what was dropped.
    const dropped = async dataTransfer => {
        const entries = [];
        for (const item of dataTransfer.items || []) {
            const entry = item.webkitGetAsEntry && item.webkitGetAsEntry();
            if (entry) entries.push(entry);
        }
        if (!entries.length)
            return Array.from(dataTransfer.files || [], file => ({file, path: file.name}));

        const out = [];
        const walk = async (entry, path) => {
            if (entry.isFile) {
                const file = await new Promise((resolve, reject) => entry.file(resolve, reject));
                out.push({file, path: path + entry.name});
            } else if (entry.isDirectory) {
                const reader = entry.createReader();
                for (;;) {
                    const batch = await new Promise((resolve, reject) => reader.readEntries(resolve, reject));
                    if (!batch.length) break;
                    for (const child of batch) await walk(child, path + entry.name + '/');
                }
            }
        };
        for (const entry of entries) await walk(entry, '');
        return out;
    };

    // ---- storing --------------------------------------------------------------

    // Runs in a worker, because createSyncAccessHandle exists only there. One
    // message per file: {name, file} copies a File, {name, text} writes text.
    const workerSource = `
        onmessage = async event => {
            const {directory, name, file, text} = event.data;
            try {
                const root = await navigator.storage.getDirectory();
                const dir = await root.getDirectoryHandle(directory, {create: true});
                const handle = await dir.getFileHandle(name, {create: true});
                const access = await handle.createSyncAccessHandle();
                try {
                    access.truncate(0);
                    if (text !== undefined) {
                        access.write(new TextEncoder().encode(text), {at: 0});
                    } else {
                        const reader = file.stream().getReader();
                        let at = 0, reported = 0;
                        for (;;) {
                            const {done, value} = await reader.read();
                            if (done) break;
                            let written = 0;
                            while (written < value.length)
                                written += access.write(value.subarray(written), {at: at + written});
                            at += value.length;
                            if (at - reported >= (8 << 20)) {
                                reported = at;
                                postMessage({progress: at});
                            }
                        }
                        if (at !== file.size) throw new Error('copied ' + at + ' of ' + file.size + ' bytes');
                    }
                    access.flush();
                } finally {
                    access.close();
                }
                postMessage({done: true});
            } catch (error) {
                postMessage({error: (error && error.name === 'QuotaExceededError') ? 'the browser has no room for it'
                                                                                   : String(error && error.message || error)});
            }
        };`;

    // Copies the checked files to OPFS, the manifest last. Throws why it could not.
    const store = async (files, progress) => {
        if (!hasOpfs()) throw new Error('this browser has no private file storage for pages here');

        const total = files.reduce((sum, f) => sum + f.size, 0);
        try {
            navigator.storage.persist && await navigator.storage.persist();
        } catch (e) {}
        try {
            const estimate = navigator.storage.estimate && await navigator.storage.estimate();
            if (estimate && estimate.quota && estimate.quota - estimate.usage < total + (64 << 20))
                throw new Error('the browser allows this page ' + gigabytes(estimate.quota - estimate.usage) +
                                ' of storage, and ' + gigabytes(total) + ' is needed');
        } catch (e) {
            if (e instanceof Error && /storage, and/.test(e.message)) throw e;
        }

        // The manifest goes first, so an old copy is not taken for a whole one
        // while the new one is half written.
        const directory = await openDirectory(true);
        try {
            await directory.removeEntry(manifestName);
        } catch (e) {}

        const worker = new Worker(URL.createObjectURL(new Blob([workerSource], {type: 'text/javascript'})));
        const send = message => new Promise((resolve, reject) => {
            worker.onmessage = event => {
                const data = event.data;
                if (data.error) reject(new Error(data.error));
                else if (data.done) resolve();
                else if (data.progress !== undefined && message.onProgress) message.onProgress(data.progress);
            };
            worker.onerror = event => {
                event.preventDefault();
                reject(new Error(event.message || 'the copying worker failed'));
            };
            const {onProgress, ...payload} = message;
            worker.postMessage(payload);
        });

        try {
            let done = 0;
            for (const f of files) {
                await send({directory: directoryName, name: f.name, file: f.file,
                            onProgress: bytes => progress(done + bytes, total, f.name)});
                done += f.size;
                progress(done, total, f.name);
            }
            const manifest = {version: 1, time: Date.now(), files: files.map(f => ({name: f.name, size: f.size}))};
            await send({directory: directoryName, name: manifestName, text: JSON.stringify(manifest)});
        } finally {
            worker.terminate();
        }
    };

    // ---- the chooser -----------------------------------------------------------

    // `ui` is index.html's: the elements, and show()/flash() to report with.
    const choose = (ui, memoryConstrained) => new Promise(resolve => {
        const $ = id => document.getElementById(id);
        const panel = $('choose');
        const own = $('chooseOwn');
        const ownWhy = $('chooseOwnWhy');
        const ownPanel = $('ownPanel');
        const status = $('ownStatus');
        const folderInput = $('folderInput');
        const filesInput = $('filesInput');
        let busy = false;

        panel.classList.remove('hidden');
        if (memoryConstrained) {
            own.disabled = true;
            ownWhy.classList.remove('hidden');
        }

        const say = (text, bad) => {
            status.textContent = text;
            status.classList.toggle('bad', !!bad);
        };

        const finish = result => {
            panel.classList.add('hidden');
            resolve(result);
        };

        $('chooseDemo').addEventListener('click', () => {
            if (busy) return;
            remember('demo');
            finish({kind: 'demo'});
        });

        own.addEventListener('click', async () => {
            if (memoryConstrained || busy) return;
            // Already stored (the demo was played since): no need to pick again.
            busy = true;
            const stored = await loadStored();
            busy = false;
            if (stored) {
                remember('full');
                finish({kind: 'full', files: stored, stored: true});
                return;
            }
            ownPanel.classList.remove('hidden');
            own.classList.add('hidden');
        });

        $('pickFolder').addEventListener('click', () => busy || folderInput.click());
        $('pickFiles').addEventListener('click', () => busy || filesInput.click());

        const use = async picked => {
            if (busy) return;
            busy = true;
            try {
                say('Checking ' + picked.length + ' file' + (picked.length === 1 ? '' : 's') + '...');
                const result = await check(picked);
                if (result.problem) {
                    say(result.problem, true);
                    return;
                }
                const total = result.files.reduce((sum, f) => sum + f.size, 0);
                say('Found Doom 3 (' + gigabytes(total) + '). Copying it into this browser...');
                try {
                    await store(result.files, (done, all, name) =>
                        say('Copying ' + name + ' into this browser: ' + megabytes(done) + ' of ' +
                            megabytes(all) + ' (' + Math.floor(done / all * 100) + '%)'));
                } catch (e) {
                    const why = e && e.message || String(e);
                    console.warn('dhewm3: could not keep the Doom 3 files in this browser: ' + why);
                    ui.flash('Your Doom 3 files could not be kept in this browser (' + why +
                             '): they are used for this visit only.', 15000);
                    remember('full');
                    finish({kind: 'full', files: result.files, stored: false});
                    return;
                }
                remember('full');
                const files = await loadStored();
                if (!files) throw new Error('the copy could not be read back');
                console.log('dhewm3: your Doom 3 files are stored in this browser (' + gigabytes(total) + ')');
                finish({kind: 'full', files, stored: true});
            } catch (e) {
                say('Something went wrong: ' + (e && e.message || e), true);
            } finally {
                busy = false;
            }
        };

        folderInput.addEventListener('change', () => {
            const picked = Array.from(folderInput.files, file => ({file, path: file.webkitRelativePath}));
            folderInput.value = '';
            if (picked.length) use(picked);
        });
        filesInput.addEventListener('change', () => {
            const picked = Array.from(filesInput.files, file => ({file, path: ''}));
            filesInput.value = '';
            if (picked.length) use(picked);
        });

        // Dropped anywhere on the page while the own-files panel is open.
        document.addEventListener('dragover', event => {
            if (ownPanel.classList.contains('hidden') || panel.classList.contains('hidden')) return;
            event.preventDefault();
            ownPanel.classList.add('dropping');
        });
        document.addEventListener('dragleave', () => ownPanel.classList.remove('dropping'));
        document.addEventListener('drop', event => {
            if (ownPanel.classList.contains('hidden') || panel.classList.contains('hidden')) return;
            event.preventDefault();
            ownPanel.classList.remove('dropping');
            dropped(event.dataTransfer).then(picked => {
                if (picked.length) use(picked);
                else say('Nothing was dropped that could be read.', true);
            }, e => say('The dropped files could not be read: ' + (e && e.message || e), true));
        });
    });

    // ---- deciding --------------------------------------------------------------

    // Resolves to {kind: 'demo'} or {kind: 'full', files: [{name, size, file}], stored}.
    const decide = async ({ui, memoryConstrained}) => {
        let action = null;
        let wipeAll = false; // with clearCache=all, which sys/web/Storage.js carries out
        try {
            const url = new URL(location.href);
            action = url.searchParams.get('gameData');
            wipeAll = url.searchParams.get('clearCache') === 'all';
            if (action !== null) {
                url.searchParams.delete('gameData');
                history.replaceState(history.state, '', url.href);
            }
        } catch (e) {}

        if (action === 'forget') {
            await forget();
            ui.flash(wipeAll ? 'Everything dhewm3 kept in this browser is deleted: the demo, your ' +
                               'settings, your savegames and your Doom 3 files.'
                             : 'Your Doom 3 files were deleted from this browser.', wipeAll ? 12000 : 8000, wipeAll);
            return choose(ui, memoryConstrained);
        }
        if (action === 'demo') {
            remember('demo');
            return {kind: 'demo'};
        }
        if (action === 'choose')
            return choose(ui, memoryConstrained);

        // The demo chosen last time wins over a stored copy of Doom 3, which
        // stays stored ("Use my Doom 3 files..." picks it up again at once).
        if (remembered() === 'demo') return {kind: 'demo'};
        if (!memoryConstrained) {
            const files = await loadStored();
            if (files) return {kind: 'full', files, stored: true};
        }
        if (await demoStored()) return {kind: 'demo'};
        return choose(ui, memoryConstrained);
    };

    window.Dhewm3GameData = {decide, forget, check, needed};
})();
