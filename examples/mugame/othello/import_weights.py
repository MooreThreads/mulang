#!/usr/bin/env python3
"""One-time import of alpha-zero-general's legacy 8x8 PyTorch checkpoint."""
import argparse
import hashlib
from collections import OrderedDict
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('checkpoint', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    import torch
    torch.set_num_threads(1)
    checkpoint = torch.load(args.checkpoint, map_location='cpu', weights_only=True)
    state = checkpoint['state_dict']
    expected = {}
    for i, inputs in ((1, 1), (2, 512), (3, 512), (4, 512)):
        expected[f'conv{i}.weight'] = (512, inputs, 3, 3)
        expected[f'conv{i}.bias'] = (512,)
    for name, channels in [('bn1', 512), ('bn2', 512), ('bn3', 512), ('bn4', 512), ('fc_bn1', 1024), ('fc_bn2', 512)]:
        for field in ('weight', 'bias', 'running_mean', 'running_var'):
            expected[f'{name}.{field}'] = (channels,)
    for i, inputs, outputs in ((1, 8192, 1024), (2, 1024, 512), (3, 512, 65), (4, 512, 1)):
        expected[f'fc{i}.weight'] = (outputs, inputs)
        expected[f'fc{i}.bias'] = (outputs,)
    # Old files lack these training-only counters; never create inference weights.
    inference = OrderedDict((key, value.detach().cpu().contiguous()) for key, value in state.items()
                            if not key.endswith('.num_batches_tracked'))
    if set(inference) != set(expected):
        raise ValueError('checkpoint does not match the 8x8 512-channel network')
    for key, value in inference.items():
        if value.dtype != torch.float32 or tuple(value.shape) != expected[key] or not torch.isfinite(value).all():
            raise ValueError(f'invalid parameter: {key}')
        if key.endswith('.running_var') and (value < 0).any():
            raise ValueError(f'negative running variance: {key}')
    args.output.parent.mkdir(parents=True, exist_ok=True)
    torch.save(inference, args.output)
    print(f'Source SHA256: {hashlib.sha256(args.checkpoint.read_bytes()).hexdigest()}')
    print(f'Wrote {len(inference)} tensors to {args.output} ({args.output.stat().st_size} bytes)')


if __name__ == '__main__':
    main()
