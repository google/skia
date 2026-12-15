Added unbounded `SkPictureRecorder::beginRecording()` overloads (taking an
optional `SkBBoxHierarchy` or `SkBBHFactory*` without an initial cull rect) so
recording canvases can start unbounded at origin `(0, 0)` without float32 clip
precision loss from giant sentinel cull rects.
