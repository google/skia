FROM gcr.io/skia-public/debugger-app-base@sha256:35e30c968c5efc968f70528b7b9146e23d97edb81030a334f437f5d2c1a48670

COPY canvaskit.js /usr/local/share/debugger-app/canvaskit.js
COPY canvaskit.wasm /usr/local/share/debugger-app/canvaskit.wasm
COPY version.js /usr/local/share/debugger-app/version.js
COPY index.d.ts /usr/local/share/debugger-app/index.d.ts

CMD ["/usr/local/bin/debugger", "--help"]