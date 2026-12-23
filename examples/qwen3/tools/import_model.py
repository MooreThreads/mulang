#!/usr/bin/env python3
"""Prepare immutable float32 matrix files and a native byte-level BPE table."""
import argparse
import hashlib
import json
from pathlib import Path
import struct


def digest(path):
    h = hashlib.sha256()
    with path.open('rb') as f:
        while block := f.read(1024 * 1024):
            h.update(block)
    return h.hexdigest()


def tokenizer(source, target):
    data = json.loads(source.read_text())
    model = data['model']
    assert model['type'] == 'BPE' and data['normalizer'] in (None, {'type': 'NFC'})
    assert not model.get('dropout') and not model.get('byte_fallback')
    split, byte_level = data['pre_tokenizer']['pretokenizers']
    assert split['type'] == 'Split' and split['behavior'] == 'Isolated'
    assert byte_level['type'] == 'ByteLevel' and not byte_level['add_prefix_space'] and not byte_level['use_regex']
    values = list(range(33, 127)) + list(range(161, 173)) + list(range(174, 256))
    codes = values[:]
    extra = 0
    for value in range(256):
        if value not in values:
            values.append(value)
            codes.append(256 + extra)
            extra += 1
    decode = {chr(code): value for code, value in zip(codes, values)}
    def piece(value):
        return bytes(decode[c] for c in value)
    with target.open('wb') as f:
        def integer(value): f.write(struct.pack('<I', value))
        def text(value): integer(len(value)); f.write(value)
        f.write(b'MLGBPE1\0')
        integer(1 if data['normalizer'] else 0)
        text(split['pattern']['Regex'].encode())
        integer(len(model['vocab']))
        for word, index in model['vocab'].items():
            integer(index); text(piece(word))
        integer(len(model['merges']))
        for merge in model['merges']:
            left, right = merge.split(' ') if isinstance(merge, str) else merge
            text(piece(left)); text(piece(right))
        integer(len(data['added_tokens']))
        for value in data['added_tokens']:
            assert not value['single_word'] and not value['lstrip'] and not value['rstrip']
            integer(value['id']); text(value['content'].encode())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path, help='musaInfer/qwen3 directory')
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    import torch
    torch.set_num_threads(1)
    checkpoint = args.source / 'qwen3-0.6B-base.pth'
    state = torch.load(checkpoint, map_location='cpu', weights_only=True, mmap=True)
    assert len(state) == 311
    args.output.mkdir(parents=True, exist_ok=True)
    tensors = args.output / 'tensors'
    tensors.mkdir(exist_ok=True)
    manifest = {'format': 'mulang-f32-matrices-v1', 'source': str(checkpoint.resolve()),
                'source_sha256': digest(checkpoint), 'runtime_dtype': 'float32', 'parameters': {}}
    shared = {}
    for i, (name, value) in enumerate(state.items()):
        assert value.dtype in (torch.bfloat16, torch.float32) and value.ndim in (1, 2)
        array = value.float().contiguous().numpy()
        checksum = hashlib.sha256(memoryview(array).cast('B')).hexdigest()
        key = (tuple(array.shape), checksum)
        filename = shared.get(key)
        if filename is None:
            filename = 'tensors/' + name.replace('.', '_') + '.f32'
            array.tofile(args.output / filename)
            shared[key] = filename
        manifest['parameters'][name] = {'file': filename, 'shape': list(value.shape), 'sha256': checksum}
        if (i + 1) % 50 == 0 or i + 1 == len(state):
            print(f'Prepared {i + 1}/{len(state)} tensors', flush=True)
    tokenizer(args.source / 'tokenizer-base.json', args.output / 'tokenizer.bin')
    (args.output / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    print(f'Ready: {args.output}; {len(shared)} unique float32 tensors; original values preserved')


if __name__ == '__main__':
    main()
