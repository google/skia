FROM gcr.io/skia-public/shaders-base@sha256:40dcc94fb94a089f1824df27c6050781c3bdf5cbf2db4c590b3fd8dfd305ab9a

COPY canvaskit.js /usr/local/share/shaders/dist/canvaskit.js
COPY canvaskit.wasm /usr/local/share/shaders/dist/canvaskit.wasm
COPY version.js /usr/local/share/shaders/dist/version.js

CMD ["/usr/local/bin/shaders", "--help"]