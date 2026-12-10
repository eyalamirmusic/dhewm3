// The JS half of the web build's demo download (sys/eacp/DemoData.cpp).
//
// The Doom 3 demo installer is 485 MB, and a page has only memory to keep it
// in, so it is never kept: fetch() streams it, and each piece is handed to
// _dhewm3_demo_fetch_chunk, which inflates it and writes the pk4 out of the
// tar inside, before the next piece is read. A dropped connection is resumed
// with a Range request from the byte it stopped at; a server that ignores the
// Range gets the start of its answer skipped instead. The reading yields to the
// page every few milliseconds, so the progress screen keeps drawing however
// fast the server is.
//
// Where it comes from is decided at run time, by dhewm3_demo_resolve_url: the
// page's ?demoUrl=<url> query parameter, else Module.dhewm3DemoUrl, else the
// build's DHEWM3_WEB_DEMO_URL, else the installer's own address (which sends
// no CORS headers, so only works from a page served by the same host). A
// "{url}" in it is replaced by the original address, URL-encoded, for a
// generic proxy that takes its target as a parameter.
//
// The page can follow along through Module.dhewm3DemoStatus(kind, detail):
// 'start' (url), 'retry' (attempt), 'error' (message), 'done'.

addToLibrary({
  $Dhewm3Demo__deps: ['malloc', 'free', '$withStackSave', '$stringToUTF8OnStack',
                      'dhewm3_demo_fetch_chunk', 'dhewm3_demo_fetch_done'],
  $Dhewm3Demo: {
    generation: 0,
    controller: null,
    buffer: 0,
    bufferSize: 0,

    notify(kind, detail) {
      try {
        if (typeof Module['dhewm3DemoStatus'] === 'function') Module['dhewm3DemoStatus'](kind, detail);
      } catch (e) {}
    },

    describe(error) {
      if (!error) return 'unknown error';
      if (error.name === 'TypeError')
        return `${error.message} (server unreachable, or no CORS headers)`;
      return error.message || String(error);
    },

    finish(generation, error) {
      if (generation !== Dhewm3Demo.generation) return;
      Dhewm3Demo.controller = null;
      if (Dhewm3Demo.buffer) {
        _free(Dhewm3Demo.buffer);
        Dhewm3Demo.buffer = 0;
        Dhewm3Demo.bufferSize = 0;
      }
      Dhewm3Demo.notify(error ? 'error' : 'done', error || undefined);
      if (error)
        withStackSave(() => _dhewm3_demo_fetch_done(stringToUTF8OnStack(error)));
      else
        _dhewm3_demo_fetch_done(0);
    },

    // One piece into the C++ side, through a heap buffer kept between pieces.
    // False when it has refused the stream (it knows why).
    push(bytes) {
      if (bytes.length > Dhewm3Demo.bufferSize) {
        if (Dhewm3Demo.buffer) _free(Dhewm3Demo.buffer);
        Dhewm3Demo.bufferSize = Math.max(bytes.length, 1 << 20);
        Dhewm3Demo.buffer = _malloc(Dhewm3Demo.bufferSize);
      }
      HEAPU8.set(bytes, Dhewm3Demo.buffer);
      return _dhewm3_demo_fetch_chunk(Dhewm3Demo.buffer, bytes.length) !== 0;
    },

    async run(generation, url) {
      const live = () => generation === Dhewm3Demo.generation;
      const maxAttempts = 8;
      let received = 0;
      let attempts = 0;
      let lastYield = performance.now();

      Dhewm3Demo.notify('start', url);

      while (live()) {
        const controller = new AbortController();
        Dhewm3Demo.controller = controller;
        let response;

        try {
          const init = {signal: controller.signal, cache: 'no-store'};
          if (received > 0) init.headers = {'Range': `bytes=${received}-`};
          response = await fetch(url, init);
        } catch (error) {
          if (!live()) return;
          // Nothing has arrived yet: most likely CORS or a wrong address,
          // which trying again does not fix.
          if (received === 0 || ++attempts > maxAttempts)
            return Dhewm3Demo.finish(generation, Dhewm3Demo.describe(error));
          Dhewm3Demo.notify('retry', attempts);
          await new Promise(resolve => setTimeout(resolve, 1000 * attempts));
          continue;
        }

        if (!live()) return;

        if (!response.ok || !response.body)
          return Dhewm3Demo.finish(generation,
              `the server answered HTTP ${response.status} ${response.statusText || ''}`.trim());

        // Resuming, and the server sent the whole file again: skip what is in.
        let skip = received > 0 && response.status !== 206 ? received : 0;
        const reader = response.body.getReader();

        try {
          while (true) {
            const {done, value} = await reader.read();
            if (!live()) {
              reader.cancel().catch(() => {});
              return;
            }
            if (done) return Dhewm3Demo.finish(generation, null);

            let bytes = value;
            if (skip > 0) {
              const n = Math.min(skip, bytes.length);
              skip -= n;
              bytes = bytes.subarray(n);
            }
            if (bytes.length === 0) continue;

            if (!Dhewm3Demo.push(bytes)) {
              reader.cancel().catch(() => {});
              return Dhewm3Demo.finish(generation, null);
            }
            received += bytes.length;
            attempts = 0;

            if (performance.now() - lastYield > 12) {
              await new Promise(resolve => setTimeout(resolve, 0));
              lastYield = performance.now();
            }
          }
        } catch (error) {
          if (!live()) return;
          if (++attempts > maxAttempts)
            return Dhewm3Demo.finish(generation, Dhewm3Demo.describe(error));
          console.warn(`dhewm3: the demo download broke off at ${received} bytes ` +
                       `(${Dhewm3Demo.describe(error)}), resuming`);
          Dhewm3Demo.notify('retry', attempts);
          await new Promise(resolve => setTimeout(resolve, 1000 * attempts));
        }
      }
    },
  },

  dhewm3_demo_resolve_url__deps: ['$UTF8ToString', '$stringToNewUTF8'],
  dhewm3_demo_resolve_url: (defaultPtr, originalPtr) => {
    const original = UTF8ToString(originalPtr);
    let url = '';
    try {
      url = new URLSearchParams(location.search).get('demoUrl') || '';
    } catch (e) {}
    if (!url && typeof Module['dhewm3DemoUrl'] === 'string') url = Module['dhewm3DemoUrl'];
    if (!url) url = UTF8ToString(defaultPtr);
    if (!url) url = original;
    url = url.split('{url}').join(encodeURIComponent(original));
    return stringToNewUTF8(url);
  },

  dhewm3_demo_fetch_start__deps: ['$Dhewm3Demo', '$UTF8ToString'],
  dhewm3_demo_fetch_start: (urlPtr) => {
    const generation = ++Dhewm3Demo.generation;
    const url = UTF8ToString(urlPtr);
    Dhewm3Demo.run(generation, url)
        .catch(error => Dhewm3Demo.finish(generation, Dhewm3Demo.describe(error)));
  },

  dhewm3_demo_fetch_abort__deps: ['$Dhewm3Demo'],
  dhewm3_demo_fetch_abort: () => {
    ++Dhewm3Demo.generation;
    const controller = Dhewm3Demo.controller;
    Dhewm3Demo.controller = null;
    if (controller) controller.abort();
  },
});
