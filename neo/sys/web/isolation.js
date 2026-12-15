/*
  dhewm3 - the service worker that makes the page cross-origin isolated.

  The engine is a -pthread build (its sound plays from an AudioWorklet, which
  needs a memory shared between threads), and a browser hands out a
  SharedArrayBuffer only to a page served with

      Cross-Origin-Opener-Policy: same-origin
      Cross-Origin-Embedder-Policy: require-corp

  A static host like GitHub Pages cannot send headers of its own, so
  index.html registers this worker and reloads once: from then on the page,
  dhewm3.js (in the page and in every worker it starts) and dhewm3.wasm come
  through here, and each same-origin response gets the two headers added (and
  Cross-Origin-Resource-Policy, which require-corp asks of a subresource).

  Cross-origin requests are left alone. The one the page makes, the demo
  download through its relay (sys/web/DemoFetch.js), is a CORS fetch, which
  require-corp lets through.

  A server that sends the headers itself (eacp's Launch.mjs --isolated, the
  dhewm3-run target) makes the page isolated without this, and index.html
  then never registers it.
*/

self.addEventListener('install', () => self.skipWaiting());
self.addEventListener('activate', event => event.waitUntil(self.clients.claim()));

self.addEventListener('fetch', event => {
    const request = event.request;

    if (new URL(request.url).origin !== self.location.origin)
        return;

    // A request the browser makes for a devtools cache check, which fetch()
    // would refuse here.
    if (request.cache === 'only-if-cached' && request.mode !== 'same-origin')
        return;

    event.respondWith(fetch(request).then(response => {
        // An opaque or an error response has no headers to change.
        if (response.status === 0)
            return response;

        const headers = new Headers(response.headers);
        headers.set('Cross-Origin-Opener-Policy', 'same-origin');
        headers.set('Cross-Origin-Embedder-Policy', 'require-corp');
        headers.set('Cross-Origin-Resource-Policy', 'same-origin');

        return new Response(response.body, {
            status: response.status,
            statusText: response.statusText,
            headers,
        });
    }));
});
