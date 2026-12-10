// A CORS relay for one file: the Doom 3 demo installer the web build of dhewm3
// streams at startup (neo/sys/eacp/DemoData.cpp, neo/sys/web/DemoFetch.js).
//
// The host that keeps the installer sends no CORS headers, so a page cannot
// read it. This Worker fetches it on the page's behalf and passes the body
// straight through - streamed, never buffered or cached - with the CORS headers
// added. It is not an open proxy: the upstream address is fixed, every other
// path is a 404, and only the origins below are given CORS headers.

const UPSTREAM =
  'https://files.holarse-linuxgaming.de/native/Spiele/Doom%203/Demo/doom3-linux-1.1.1286-demo.x86.run';

// The pages allowed to read it: the GitHub Pages site, and local servers for
// testing. Add an origin here when the site moves.
const ALLOWED_ORIGINS = [
  /^https:\/\/eyalamirmusic\.github\.io$/,
  /^http:\/\/localhost(:\d+)?$/,
  /^http:\/\/127\.0\.0\.1(:\d+)?$/,
];

// Served at the root, and under the installer's own name for readability.
const PATHS = new Set(['/', '/doom3-linux-1.1.1286-demo.x86.run']);

const PASSED_THROUGH = ['Content-Length', 'Content-Range', 'Accept-Ranges', 'ETag',
                        'Content-Type', 'Last-Modified'];

function corsHeaders(request) {
  const headers = new Headers({'Vary': 'Origin'});
  const origin = request.headers.get('Origin');

  if (origin && ALLOWED_ORIGINS.some(pattern => pattern.test(origin))) {
    headers.set('Access-Control-Allow-Origin', origin);
    headers.set('Access-Control-Expose-Headers',
                'Content-Length, Content-Range, Accept-Ranges, ETag');
  }

  return headers;
}

export default {
  async fetch(request) {
    const url = new URL(request.url);

    if (!PATHS.has(url.pathname))
      return new Response('Not found\n', {status: 404});

    const headers = corsHeaders(request);

    if (request.method === 'OPTIONS') {
      headers.set('Access-Control-Allow-Methods', 'GET, HEAD, OPTIONS');
      headers.set('Access-Control-Allow-Headers', 'Range');
      headers.set('Access-Control-Max-Age', '86400');
      return new Response(null, {status: 204, headers});
    }

    if (request.method !== 'GET' && request.method !== 'HEAD') {
      headers.set('Allow', 'GET, HEAD, OPTIONS');
      return new Response('Method not allowed\n', {status: 405, headers});
    }

    // Only the Range goes upstream: nothing else of the page's request is the
    // upstream host's business.
    const upstreamHeaders = new Headers();
    const range = request.headers.get('Range');
    if (range)
      upstreamHeaders.set('Range', range);

    let upstream;
    try {
      upstream = await fetch(UPSTREAM, {
        method: request.method,
        headers: upstreamHeaders,
        redirect: 'follow',
        // 485 MB is past what the edge cache takes, and caching it is not the
        // point: the body is relayed as it arrives.
        cf: {cacheTtl: 0, cacheEverything: false},
      });
    } catch (error) {
      headers.set('Content-Type', 'text/plain');
      return new Response(`Upstream fetch failed: ${error}\n`, {status: 502, headers});
    }

    for (const name of PASSED_THROUGH) {
      const value = upstream.headers.get(name);
      if (value !== null)
        headers.set(name, value);
    }
    headers.set('Cache-Control', 'no-store');

    return new Response(request.method === 'HEAD' ? null : upstream.body, {
      status: upstream.status,
      statusText: upstream.statusText,
      headers,
    });
  },
};
