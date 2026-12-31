FROM gcr.io/skia-public/debugger-app-base@sha256:51bc81c3b3dd3e6f590356e3ef96743d128e6c9f3ce3f570cb15ec435b22bb99

COPY canvaskit.js /usr/local/share/debugger-app/canvaskit.js
COPY canvaskit.wasm /usr/local/share/debugger-app/canvaskit.wasm
COPY version.js /usr/local/share/debugger-app/version.js
COPY index.d.ts /usr/local/share/debugger-app/index.d.ts

CMD ["/usr/local/bin/debugger", "--help"]