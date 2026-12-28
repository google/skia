FROM gcr.io/skia-public/shaders-base@sha256:68075c22622aca83c8b2424e5b772c47792d4cd7e65528508cdd626e1ef8cae2

COPY canvaskit.js /usr/local/share/shaders/dist/canvaskit.js
COPY canvaskit.wasm /usr/local/share/shaders/dist/canvaskit.wasm
COPY version.js /usr/local/share/shaders/dist/version.js

CMD ["/usr/local/bin/shaders", "--help"]