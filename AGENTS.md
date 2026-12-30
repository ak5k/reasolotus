# ReaSolotus

## Realtime rule

Treat the code that REAPER calls repeatedly as realtime critical: every `IReaperControlSurface` callback, such as `SetSurfaceMute` and `SetSurfaceSolo`, `Run` and any other timer, and the toggle state query. REAPER calls them on its main thread, but a slow one delays the control surfaces and the user interface during a live mix.

- **Don't** allocate or free memory, lock, wait, do file or network I/O, write to the console, or loop without a bound there. Containers and strings that can grow count as allocations.
- **Do** get buffers, indices, and parsed project state ready beforehand: when the plugin loads, in the Init and on/off actions, or when the track list changes. The callbacks only reuse them.
- **Fall back explicitly**: if a buffer is still too small, the callback leaves the project unchanged and marks the work for the next preparation step. A test covers it.
- Calls into REAPER are the one exception, since we don't control what they do. Make as few as possible.

The `rtsan` preset enforces this: tests run these callbacks as nonblocking code, and only the fake REAPER may block.
