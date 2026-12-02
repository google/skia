#include <metal_stdlib>
#include <simd/simd.h>
#ifdef __clang__
#pragma clang diagnostic ignored "-Wall"
#endif
using namespace metal;
struct Inputs {
    uint3 sk_LocalInvocationID;
    uint sk_SubgroupID;
};
struct outputBlock {
    uint values[1];
};
struct Globals {
    device outputBlock* _anonInterface0;
};
kernel void computeMain(uint3 sk_LocalInvocationID [[thread_position_in_threadgroup]], uint sk_SubgroupID [[simdgroup_index_in_threadgroup]], device outputBlock& _anonInterface0 [[buffer(0)]]) {
    Globals _globals{&_anonInterface0};
    (void)_globals;
    Inputs _in = { sk_LocalInvocationID, sk_SubgroupID };
    uint id = _in.sk_LocalInvocationID.x;
    uint value = _globals._anonInterface0->values[id];
    if ((_in.sk_SubgroupID & 1u) == 0u) {
        value = simd_sum(value);
    } else {
        value = simd_broadcast_first(value);
    }
    uint steps = (_in.sk_SubgroupID & 3u) + 1u;
    for (uint _0_step = 0u;_0_step < steps; ++_0_step) {
        value += simd_prefix_exclusive_sum(1u) + 1u;
    }
    _globals._anonInterface0->values[id] = value;
    return;
}
