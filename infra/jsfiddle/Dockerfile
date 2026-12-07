FROM gcr.io/skia-public/jsfiddle-base@sha256:8cbc96f870c35e8126be8ef83ab94c8c9c706f6350e1ce7a81288fe92fe6676c

COPY canvaskit.js /usr/local/share/jsfiddle/dist/canvaskit.js
COPY canvaskit.wasm /usr/local/share/jsfiddle/dist/canvaskit.wasm
COPY version.js /usr/local/share/jsfiddle/dist/version.js
COPY index.d.ts /usr/local/share/jsfiddle/dist/index.d.ts

CMD ["/usr/local/bin/jsfiddle", "--help"]