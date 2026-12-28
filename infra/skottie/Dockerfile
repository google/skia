FROM gcr.io/skia-public/skottie-base@sha256:49204189d9db762de93008ff0cf62bc82a45b02fffbfaaf30f70a047ef2a734d

COPY canvaskit.js /usr/local/share/skottie/canvaskit.js
COPY canvaskit.wasm /usr/local/share/skottie/canvaskit.wasm
COPY version.js /usr/local/share/skottie/version.js

CMD ["/usr/local/bin/skottie", "--help"]