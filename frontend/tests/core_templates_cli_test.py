#!/usr/bin/env python3
"""Portable Core definitions: source-free new Tensor instances and relocation."""
from pathlib import Path
import os
import struct
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
stdlib = Path(__file__).resolve().parents[2] / "stdlib"


def invoke(*args, ok=True, env=None):
    result = subprocess.run([str(compiler), *map(str, args), "--root", str(stdlib)], text=True,
                            capture_output=True, timeout=90, env=env)
    if ok and result.returncode:
        raise AssertionError(f"{args}: {result.stdout}{result.stderr}")
    if not ok:
        assert result.returncode, f"unexpected success: {args}"
    return result.stdout if ok else result.stderr


def public_copy(source, target, drop_templates=False, corrupt=False, old_version=False):
    data = bytearray(source.read_bytes())
    count = struct.unpack_from('<H', data, 12)[0]
    directory = struct.unpack_from('<I', data, 24)[0]
    found = False
    for i in range(count):
        entry = directory + 20 * i
        kind = struct.unpack_from('<H', data, entry)[0]
        if kind == 10 or (kind == 15 and drop_templates):
            struct.pack_into('<H', data, entry, 60000 + i)
        if kind == 15:
            found = True
            if old_version:
                offset, size = struct.unpack_from('<II', data, entry + 4)
                payload = bytes(data[offset:offset + size])
                assert b'mulang-core-templates-v5' in payload
                data[offset:offset + size] = payload.replace(b'mulang-core-templates-v5', b'mulang-core-templates-v3', 1)
            if corrupt:
                offset, size = struct.unpack_from('<II', data, entry + 4)
                data[offset + size - 1] ^= 1
    assert found, 'library must contain an independent Core template section'
    target.write_bytes(data)


with tempfile.TemporaryDirectory(prefix='mulang-core-templates-') as directory:
    root = Path(directory)
    sources = root / 'sources'
    sources.mkdir()
    # The caller deliberately defines the same helper name. The library body
    # must resolve the definition-site private helper by declaration identity.
    (sources / 'left.ms').write_text('''module left;from std.tensor import DType;
val bias=10;
def helper(x:Int):Int { return x+bias; }
export record Box[T] { value:T }
export def id[T](x:T):T { return x; }
export def count[D:DType,Shape:Int...](x:Tensor[D,Shape...]):Int {
    val count=x.to_array().length(); return helper(count)+bias-bias;
}
export def nested[D:DType,Shape:Int...](x:Tensor[D,Shape...]):Int { return count(x); }
export def boxed[D:DType,Shape:Int...](x:Tensor[D,Shape...]):Box[Int] { return Box[Int](count(x)); }
export def shadow[D:DType,Shape:Int...](x:Tensor[D,Shape...]):Int {
  val before=helper(1); val helper=$n:Int=>n+1; return before+helper(x.to_array().length());
}
export def shifted[D:DType,Shape:Int...](x:Tensor[D,Shape...],n:Int):Int { return count(x)+n; }
export def invalid[D:DType,Shape:Int...](x:Tensor[D,Shape...]):Int { return x.nonexistent(); }
''')
    (sources / 'right.ms').write_text('''module right;from std.tensor import DType;
def helper(x:Int):Int { return x+20; }
export def count[D:DType,N:Int](x:Tensor[D,N]):Int { return helper(x.to_array().length()); }
''')
    for name in ('left', 'right'):
        invoke('--no-cache', '--build-library', root / f'{name}.mlgb', name, '--root', sources)
        public_copy(root / f'{name}.mlgb', root / f'{name}-public.mlgb')
    public_copy(root / 'left.mlgb', root / 'missing.mlgb', drop_templates=True)
    public_copy(root / 'left.mlgb', root / 'corrupt.mlgb', corrupt=True)
    public_copy(root / 'left.mlgb', root / 'old.mlgb', old_version=True)
    sources.rename(root / 'unavailable')
    consumer = root / 'consumer.ms'
    consumer.write_text('''from std.tensor import DType,F32,F64,from_array;
import left as l; import right as r;
val bias=999;
def helper(x:Int):Int { return 999; }
val x=from_array[F64,2]([1.0,2.0]);
val y=from_array[F32,3]([1.0f,2.0f,3.0f]);
print(l.nested(x)); print(l.count(y)); print(l.count(x)); print(r.count(y));
print(l.id[Int](5)); print(l.boxed(x).value); print(l.count(from_array[F64,2,2]([1.0,2.0,3.0,4.0]))); print(l.shadow(x));
val fun=l.count[F64,2]; print(fun(x)); val partial=l.shifted[F64,2](x); print(partial(5));
''')
    expected = '12\n13\n12\n23\n5\n12\n14\n14\n12\n17\n'
    for suffix in ('', '-public'):
        args = ('--library', root / f'left{suffix}.mlgb', '--library', root / f'right{suffix}.mlgb')
        assert invoke(*args, '--no-cache', consumer) == expected
        assert invoke(*args, '--no-cache', '--print-core', consumer).startswith('mulang-core-v1')
    # Both link orders must relocate declaration references consistently.
    assert invoke('--library', root / 'right-public.mlgb', '--library', root / 'left-public.mlgb', consumer) == expected
    cache_env = dict(os.environ, MULANG_CACHE_DIR=str(root / 'cache'))
    args = ('--library', root / 'left-public.mlgb', '--library', root / 'right-public.mlgb')
    assert invoke(*args, consumer, env=cache_env) == expected
    assert invoke(*args, consumer, env=cache_env) == expected
    # Re-export after specialization and consume another shape through the
    # resulting artifact; already compiled instances are not the only supply.
    merged = root / 'merged.mlgb'
    invoke(*args, '--build-library', merged, consumer)
    later = root / 'later.ms'
    later.write_text('from std.tensor import DType,F64,from_array; import left as l; print(l.count(from_array[F64,4]([1.0,2.0,3.0,4.0])));')
    actual = invoke('--library', merged, '--no-cache', later)
    assert actual == '14\n', repr(actual)
    public_copy(merged, root / 'merged-public.mlgb')
    assert invoke('--library', root / 'merged-public.mlgb', '--no-cache', later) == '14\n'
    bad = root / 'bad.ms'
    bad.write_text('from std.tensor import DType,F64,from_array; import left as l; print(l.invalid(from_array[F64,2]([1.0,2.0])));')
    assert 'Unknown Tensor method' in invoke('--library', root / 'left-public.mlgb', '--no-cache', bad, ok=False)
    missing = invoke('--library', root / 'missing.mlgb', '--no-cache', later, ok=False)
    assert 'template body' in missing and 'rebuild' in missing
    assert 'Unsupported Core template version; rebuild' in invoke('--library', root / 'old.mlgb', '--no-cache', later, ok=False)
    assert 'Core template checksum mismatch' in invoke('--library', root / 'corrupt.mlgb', '--no-cache', later, ok=False)
    # Replacing a dependency artifact must invalidate a warm consumer cache.
    updated = root / 'unavailable' / 'left.ms'
    updated.write_text(updated.read_text().replace('val bias=10;', 'val bias=30;'))
    invoke('--no-cache', '--build-library', root / 'left-v2.mlgb', 'left', '--root', root / 'unavailable')
    public_copy(root / 'left-v2.mlgb', root / 'left-public.mlgb')
    updated.unlink()
    assert invoke(*args, consumer, env=cache_env) == '32\n33\n32\n23\n5\n32\n34\n34\n32\n37\n'
print('portable Core template tests passed')
