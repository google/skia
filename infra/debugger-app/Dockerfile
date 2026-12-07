FROM gcr.io/skia-public/debugger-app-base@sha256:ee85894d53460466dfc7ba992ca43ffca3c07a4abd4818dedc88408b306b6b88

COPY canvaskit.js /usr/local/share/debugger-app/canvaskit.js
COPY canvaskit.wasm /usr/local/share/debugger-app/canvaskit.wasm
COPY version.js /usr/local/share/debugger-app/version.js
COPY index.d.ts /usr/local/share/debugger-app/index.d.ts

CMD ["/usr/local/bin/debugger", "--help"]