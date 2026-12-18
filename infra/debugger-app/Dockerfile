FROM gcr.io/skia-public/debugger-app-base@sha256:4450c8b6b4e2dbec3b56f6c4d3e2fc1557aa9d9b8b10d61298780ef27285ea0c

COPY canvaskit.js /usr/local/share/debugger-app/canvaskit.js
COPY canvaskit.wasm /usr/local/share/debugger-app/canvaskit.wasm
COPY version.js /usr/local/share/debugger-app/version.js
COPY index.d.ts /usr/local/share/debugger-app/index.d.ts

CMD ["/usr/local/bin/debugger", "--help"]