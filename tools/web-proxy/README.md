# dhewm3-demo-proxy

The web build of dhewm3 streams the free Doom 3 demo installer
(`doom3-linux-1.1.1286-demo.x86.run`, 485 MB) when the page starts. The host
that keeps it sends no CORS headers, so a page cannot read it directly. This
Cloudflare Worker relays that one file with CORS headers added:

- The upstream address is hardcoded in `worker.js`: it is not an open proxy.
  It answers on `/` (and `/doom3-linux-1.1.1286-demo.x86.run`); every other
  path is a 404 and every method but GET, HEAD and OPTIONS a 405.
- Only the `Range` header is forwarded upstream, so the page can resume a
  dropped download. The body is streamed through, not buffered or cached.
- CORS headers go only to the origins in `ALLOWED_ORIGINS`:
  `https://eyalamirmusic.github.io`, and `http://localhost:*` and
  `http://127.0.0.1:*` for testing. Add the site's origin there if it moves.

## Deploy

```bash
cd tools/web-proxy
npx wrangler login     # once, opens the browser
npx wrangler deploy
```

Wrangler prints the Worker's URL, something like
`https://dhewm3-demo-proxy.<your-subdomain>.workers.dev/`. To try it locally
first, `npx wrangler dev` serves it on `http://localhost:8787/`:

```bash
curl -s -D - -o /dev/null -H 'Range: bytes=0-1023' -H 'Origin: http://localhost:8000' \
    http://localhost:8787/
```

should answer `206` with `Access-Control-Allow-Origin: http://localhost:8000`.

## Point the web build at it

Any one of these, from the most to the least permanent:

- **The default**: the `DHEWM3_WEB_DEMO_URL` cache variable in
  `neo/CMakeLists.txt` defaults to the deployed Worker,
  `https://dhewm3-demo-proxy.eyalamirmusic.workers.dev/`; the GitHub Pages
  build (`.github/workflows/pages.yml`) uses that default.
- **A local build**: configure with `-DDHEWM3_WEB_DEMO_URL=<url>`.
- **At run time, no rebuild**: open the page with `?demoUrl=<url>` (URL-encoded),
  or set `Module.dhewm3DemoUrl` in the page before `dhewm3.js` loads.

A `{url}` in the URL is replaced by the installer's original address,
URL-encoded, for a generic proxy that takes its target as a parameter.
