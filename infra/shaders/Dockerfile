FROM gcr.io/skia-public/shaders-base@sha256:1e65d36187cadf6dd9cba9df1d473fcfebd22b1ce03aa37579a2a94534cfc2ee

COPY canvaskit.js /usr/local/share/shaders/dist/canvaskit.js
COPY canvaskit.wasm /usr/local/share/shaders/dist/canvaskit.wasm
COPY version.js /usr/local/share/shaders/dist/version.js

CMD ["/usr/local/bin/shaders", "--help"]