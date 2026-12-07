FROM gcr.io/skia-public/skottie-base@sha256:ce65bafac58fe3e6fc06e1af50cda76b59f872dba6b6de9358b8787aa2a5ff90

COPY canvaskit.js /usr/local/share/skottie/canvaskit.js
COPY canvaskit.wasm /usr/local/share/skottie/canvaskit.wasm
COPY version.js /usr/local/share/skottie/version.js

CMD ["/usr/local/bin/skottie", "--help"]