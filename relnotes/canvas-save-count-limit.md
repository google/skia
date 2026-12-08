`SkCanvas` now has a hard limit on its save stack depth: `save()`, `saveLayer()`, and the
temporary layers that `SkCanvas` pushes for image filters abort the process if the save count
would exceed `INT_MAX`, instead of wrapping around. Clients that replay untrusted drawing commands
should cap the number of nested saves themselves.
