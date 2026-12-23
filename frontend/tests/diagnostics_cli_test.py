"""P1-07a/P0-05c: single diagnostics survive imports, caches and portable templates."""
import json
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
stdlib = Path(__file__).resolve().parents[2] / 'stdlib'

with tempfile.TemporaryDirectory(prefix='mulang-diagnostics-') as tmp:
    root = Path(tmp)
    env = dict(os.environ, MULANG_CACHE_DIR=str(root / 'cache'))

    def source(name, text):
        path = root / (name + '.ms')
        path.write_text(text)
        return path

    def run(*args, ok=False):
        p = subprocess.run([str(compiler), *map(str, args), '--root', str(root),
                            '--root', str(stdlib)], env=env, text=True,
                           capture_output=True, timeout=90)
        assert (p.returncode == 0) == ok, (args, p.stdout, p.stderr)
        if ok:
            return p.stdout
        reports = [json.loads(line[line.index('{'):]) for line in (p.stdout + p.stderr).splitlines()
                   if '{' in line]
        assert len(reports) == 1, (args, p.stdout, p.stderr)
        d = reports[0]
        assert d['code'].startswith('E_') and 'source' in d and 'origins' in d, d
        return d

    def mismatch(text, expected, found):
        path = source('mismatch', text)
        d = run('--check', '--no-cache', path)
        assert (d['code'], d['expected'], d['found']) == ('E_TYPE_MISMATCH', expected, found), d
        assert d['source'] == str(path) and d['line'] >= 1 and d['column'] >= 1, d
        return d

    first = mismatch('val x:Int="bad";val y:Bool=3;', 'Int', 'String')
    assert 'for x' in first['error'] and 'for y' not in first['error'], first
    assert len(first.get('diagnostics', [])) == 2, first
    assert 'for x' in first['diagnostics'][0]['error'], first
    assert 'for y' in first['diagnostics'][1]['error'], first
    mismatch('def f(x:Int):Int{return x;}f("bad");', 'Int', 'String')
    mismatch('def f():Int{return "bad";}', 'Int', 'String')
    mismatch('if(1){print(1);}', 'Bool', 'Int')
    mismatch('val a:Array[Int]=["bad"];', 'Array[Int]', 'Array[String]')
    mismatch('val f:()->Int=$()=>"bad";', 'Int', 'String')
    mismatch('val x:Int=1 if true else "bad";', 'Int', 'String')

    main = source('main', 'from a import result;print(result);')
    a = source('a', 'module a;\nfrom b import value;\nexport val result=value;')
    b = source('b', 'module b;\nexport val value:Int="bad";')
    for args in [('--check', '--no-cache'), ('--check',), (), ()]:
        d = run(*args, main)
        assert d['code'] == 'E_TYPE_MISMATCH' and d['source'] == str(b), d
        assert [(f['name'], f['source'], f['line']) for f in d['origins']] == [
            ('a', str(main), 1), ('b', str(a), 2)], d

    b.write_text('module b;\nexport val value=;')
    d = run('--check', main)
    assert d['code'] == 'E_PARSE' and d['source'] == str(b) and len(d['origins']) == 2, d
    b.unlink()
    d = run('--check', '--no-cache', main)
    assert d['code'] == 'E_MODULE' and [f['name'] for f in d['origins']] == ['a', 'b'], d

    # A successful dependency cache is reused, then invalidated when its source changes.
    d = run(main)
    assert d['code'] == 'E_MODULE' and d['source'] == str(a) and d['line'] == 2, d
    missing = source('missing', '\nimport nowhere as n;')
    d = run(missing)
    assert d['code'] == 'E_MODULE' and d['source'] == str(missing) and d['line'] == 2, d

    b.write_text('module b;export val value=7;')
    consumer = source('consumer', 'from a import result;val n:Bool=result;')
    for _ in range(2):
        d = run(consumer)
        assert (d['code'], d['expected'], d['found'], d['source']) == ('E_TYPE_MISMATCH', 'Bool', 'Int', str(consumer)), d
    b.write_text('module b;export val value="changed";')
    d = run(consumer)
    assert d['found'] == 'String', d

    provider = source('provider', '''module provider;
from std.tensor import DType;
export def inner[D:DType,N:Int](x:Tensor[D,N]):Int{return x.nonexistent();}
export def outer[D:DType,N:Int](x:Tensor[D,N]):Int{return inner(x);}
''')
    image = root / 'provider.mlgb'
    run('--no-cache', '--build-library', image, 'provider', ok=True)
    # Source-only, cold and warm cache must all retain the active nested chain.
    consumer.write_text('from provider import outer;from std.tensor import F32,zeros;print(outer(zeros[F32,2]()));')
    for args in [('--check', '--no-cache'), (), ()]:
        d = run(*args, consumer)
        assert all('__mulang_library__' not in f['source'] for f in d['origins']), d
        assert d['source'] == str(provider) and d['line'] == 3, d
        assert [f['name'] for f in d['origins'] if f['kind'] == 'instantiation'] == [
            '__mod_provider__outer', '__mod_provider__inner'], d

    data = bytearray(image.read_bytes())
    directory = struct.unpack_from('<I', data, 24)[0]
    for i in range(struct.unpack_from('<H', data, 12)[0]):
        entry = directory + i * 20
        if struct.unpack_from('<H', data, entry)[0] == 10:
            struct.pack_into('<H', data, entry, 65000)
    public = root / 'public.mlgb'
    public.write_bytes(data)
    provider.unlink()
    for library in (image, public):
        for args in [('--check',), ()]:
            d = run('--no-cache', '--library', library, *args, consumer)
            assert d['source'] == str(provider) and d['line'] == 3, d
            assert [f['name'] for f in d['origins'] if f['kind'] == 'instantiation'] == [
                '__mod_provider__outer', '__mod_provider__inner'], d
            assert any(f['kind'] == 'library' and f['source'] == str(library) for f in d['origins']), d

    # A stale private format with a valid outer checksum requires a rebuild.
    original = image.read_bytes()
    for old, new in [(b'mulang-cpp-library-v3-diagnostics', b'mulang-cpp-library-v2-diagnostics'),
                     (b'mulang-cpp-checker-v14-diagnostics', b'mulang-cpp-checker-v13-diagnostics')]:
        altered = bytearray(original.replace(old, new, 1))
        assert altered != original
        for i in range(struct.unpack_from('<H', altered, 12)[0]):
            entry = struct.unpack_from('<I', altered, 24)[0] + i * 20
            if struct.unpack_from('<H', altered, entry)[0] == 10:
                start = struct.unpack_from('<I', altered, entry + 4)[0] + 8
                altered[start:start + 64] = b'0' * 64
                altered[start:start + 64] = hashlib.sha256(altered).hexdigest().encode()
                break
        stale = root / 'stale.mlgb'
        stale.write_bytes(altered)
        d = run('--library', stale, consumer)
        assert d['code'] == 'E_LIBRARY' and 'version' in d['error'] and 'rebuild' in d['error'], d

    # Old portable template versions reject with an actionable library diagnostic.
    public.write_bytes(data.replace(b'mulang-core-templates-v5', b'mulang-core-templates-v4', 1))
    d = run('--library', public, consumer)
    assert d['code'] == 'E_LIBRARY' and 'rebuild' in d['error'], d
    # A valid legacy scalar descriptor can still be inspected/checked, never executed.
    def text(value):
        data = value.encode()
        return struct.pack('<I', len(data)) + data
    legacy = root / 'legacy.mllib'
    legacy.write_bytes(b'MLLIB' + struct.pack('<I', 1) + text('test') + text('')
                      + struct.pack('<Q', 7) + b''.join(text(t) + text('' if t == 'Unknown' else t) + struct.pack('<Q', 0)
                                                       for t in ('Unknown', 'Int', 'Float', 'Double', 'Bool', 'String', 'Unit'))
                      + struct.pack('<Q', 0) + struct.pack('<Q', 0))
    run('--inspect-library', legacy, ok=True)
    run('--library', legacy, '--check', source('simple', 'val x=1;'), ok=True)
    d = run('--library', legacy, root / 'simple.ms')
    assert d['code'] == 'E_LIBRARY' and 'checking only' in d['error'] and 'rebuild' in d['error'], d
    # The explicit execution guard also covers metadata-only MLMI inputs.
    interfaces = root / 'empty.mlmi'
    run('--no-cache', '--write-interfaces', interfaces, '--check', source('empty', 'val x=1;'), ok=True)
    d = run('--interfaces', interfaces, root / 'simple.ms')
    assert d['code'] == 'E_LIBRARY' and 'checking only' in d['error'], d
print('diagnostics CLI passed')
