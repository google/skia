FROM gcr.io/skia-public/jsfiddle-base@sha256:7d2a0fc74999b0e4eeaa4fb591512fe4d7feb7e5b4576d21f4143dea506564ed

COPY canvaskit.js /usr/local/share/jsfiddle/dist/canvaskit.js
COPY canvaskit.wasm /usr/local/share/jsfiddle/dist/canvaskit.wasm
COPY version.js /usr/local/share/jsfiddle/dist/version.js
COPY index.d.ts /usr/local/share/jsfiddle/dist/index.d.ts

CMD ["/usr/local/bin/jsfiddle", "--help"]