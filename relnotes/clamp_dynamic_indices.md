Added `fClampDynamicIndices` (default `false`) to `GrContextOptions` and
`skgpu::graphite::ContextOptions`. When enabled, dynamic indices into fixed-size arrays, matrices,
and vectors are clamped to `[0, count - 1]` during SPIR-V graphics shader code generation.
