FROM gcr.io/skia-public/debugger-app-base@sha256:d474401caf878cee46ad8481d5f8a46352bd7e7139d533737cc0d5461fc1707b

COPY canvaskit.js /usr/local/share/debugger-app/canvaskit.js
COPY canvaskit.wasm /usr/local/share/debugger-app/canvaskit.wasm
COPY version.js /usr/local/share/debugger-app/version.js
COPY index.d.ts /usr/local/share/debugger-app/index.d.ts

CMD ["/usr/local/bin/debugger", "--help"]