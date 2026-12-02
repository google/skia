Added `GrContextOptions::fContextWillAbandonProc` / `fContextWillAbandonContext` and
`GrContextAbandonReason` to allow Ganesh clients to be notified at most once when a
`GrDirectContext` transitions to an abandoned state (whether explicitly via
`abandonContext()` / `releaseResourcesAndAbandonContext()`, or internally due to a
flush/submit failure or lost GPU device). The callback is invoked before backend GPU
resources are released or abandoned so clients can drain off-thread readers of mapped
buffers. In addition, `GrDirectContext::submit()` now abandons the context if submission
fails or the GPU device is lost.
