Added the opt-in `SK_USE_GAMMA_24_FOR_REC2020` build flag (off by default) to redefine
`SkNamedTransferFn::kRec2020` as a pure gamma 2.4 transfer function (matching `kRec2020_10bit` and
`kRec2020_12bit`) instead of the BT.2020 inverse OETF. Gamma 2.4 will become the default in a
future change.
