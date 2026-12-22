FROM gcr.io/skia-public/debugger-app-base@sha256:325882a7cabf7dddaa233d3f2057d930ce763916c5d772c858947ef0ee144acb

COPY canvaskit.js /usr/local/share/debugger-app/canvaskit.js
COPY canvaskit.wasm /usr/local/share/debugger-app/canvaskit.wasm
COPY version.js /usr/local/share/debugger-app/version.js
COPY index.d.ts /usr/local/share/debugger-app/index.d.ts

CMD ["/usr/local/bin/debugger", "--help"]