FROM gcr.io/skia-public/skottie-base@sha256:2eedd15495362143084872b3ea4d324be82fcb3f0b989ff70869955b69c5f061

COPY canvaskit.js /usr/local/share/skottie/canvaskit.js
COPY canvaskit.wasm /usr/local/share/skottie/canvaskit.wasm
COPY version.js /usr/local/share/skottie/version.js

CMD ["/usr/local/bin/skottie", "--help"]