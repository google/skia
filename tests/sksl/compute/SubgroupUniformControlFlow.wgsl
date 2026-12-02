diagnostic(off, derivative_uniformity);
diagnostic(off, chromium.unreachable_code);
enable f16;
enable subgroups;
struct CSIn {
  @builtin(local_invocation_id) sk_LocalInvocationID: vec3<u32>,
};
struct outputBlock {
  values: array<u32>,
};
@group(0) @binding(0) var<storage, read_write> _storage0 : outputBlock;
fn _skslMain(_stageIn: CSIn, sk_SubgroupID: u32) {
  {
    let id: u32 = _stageIn.sk_LocalInvocationID.x;
    var value: u32 = _storage0.values[id];
    if (sk_SubgroupID & 1u) == 0u {
      {
        value = subgroupAdd(value);
      }
    } else {
      {
        value = subgroupBroadcastFirst(value);
      }
    }
    let steps: u32 = (sk_SubgroupID & 3u) + 1u;
    {
      var _0_step: u32 = 0u;
      for (; _0_step < steps; _0_step = _0_step + u32(1)) {
        {
          let _skTemp1 = 1u;
          value = value + (subgroupExclusiveAdd(_skTemp1) + 1u);
        }
      }
    }
    _storage0.values[id] = value;
  }
}
@compute @workgroup_size(64, 1, 1) fn main(_stageIn: CSIn, @builtin(subgroup_id) sk_SubgroupID: u32) {
  _skslMain(_stageIn, sk_SubgroupID);
}
