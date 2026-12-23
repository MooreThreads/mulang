#!/usr/bin/env python3
"""Build a relocatable Linux Othello application with its native dependencies.

Requires an existing Mulang bootstrap build, C++ compiler and ldd. Python is a
packaging tool only. The output's `othello` is a native ELF executable, linked
to the VM archive, with fixed bytecode and all game resources in its directory.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shutil
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
BASE_SYSTEM_LIBS = re.compile(r'^(libc|libm|libpthread|libdl|librt|libresolv|libutil)\.so(?:\.|$)|^ld-linux')


def run(arguments, **options):
    print('+ ' + ' '.join(map(str, arguments)), flush=True)
    return subprocess.run(list(map(str, arguments)), check=True, **options)


def modules(bytecode):
    # Published MLGB v1 section/string/extern records; the VM loader performs
    # the complete bytecode validation again when the application is launched.
    data = bytecode.read_bytes()
    magic, major, minor = struct.unpack_from('<IHH', data)
    if magic != 0x43424c4d or major != 1 or minor > 2:
        raise ValueError('unsupported bytecode format')
    pool, _, table = struct.unpack_from('<III', data, 16)
    count, _ = struct.unpack_from('<II', data, pool)
    base = pool + 8 + count*8
    strings = []
    for index in range(count):
        start, length = struct.unpack_from('<II', data, pool+8+index*8)
        strings.append(data[base+start:base+start+length].decode())
    for index in range(struct.unpack_from('<H', data, 12)[0]):
        kind, _, start, _, _, _ = struct.unpack_from('<HHIIII', data, table+index*20)
        if kind == 9:
            count = struct.unpack_from('<I', data, start)[0]
            return sorted({strings[struct.unpack_from('<I', data, start+4+index*16)[0]] for index in range(count)})
    return []


def dependencies(path):
    output = subprocess.check_output(['ldd', str(path)], text=True, env=dict(os.environ, LC_ALL='C'))
    result = {}
    for line in output.splitlines():
        if '=>' not in line:
            continue
        soname, target = line.split('=>', 1)
        soname = soname.strip()
        target = target.rsplit(' (', 1)[0].strip()
        if target == 'not found':
            raise RuntimeError(f'{path}: missing dependency {soname}')
        if target.startswith('/'):
            result[soname] = Path(target)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, default=ROOT/'build/othello-standalone')
    parser.add_argument('--weights', type=Path, default=ROOT/'build/othello/alphazero.pt')
    args = parser.parse_args()
    output = args.output.absolute()
    if platform.system() != 'Linux':
        parser.error('this packager targets Linux')
    if output.exists():
        parser.error(f'output already exists: {output}; choose a new --output directory')
    if not args.weights.is_file():
        parser.error('import the Othello checkpoint first; see examples/mugame/README.md')
    build = ROOT/'build/vm'
    if not (ROOT/'build/bootstrap/cli.mlgb').is_file():
        parser.error('run bootstrap/build.sh first')
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='.othello-package-', dir=output.parent) as temporary:
        package = Path(temporary)/'app'
        lib, share, licenses = package/'lib', package/'share', package/'licenses'
        for directory in (lib, share, licenses):
            directory.mkdir(parents=True)
        environment = dict(os.environ, MULANG_GC_OLD_MAX_BYTES='1073741824',
                           MULANG_CLASSPATH=f'{ROOT}/examples/mugame:{ROOT}/stdlib')
        bytecode = share/'othello.mlgb'
        run([ROOT/'bin/mlc', '--write-bytecode', bytecode, ROOT/'examples/mugame/othello.ms'], env=environment)
        native_modules = modules(bytecode)
        targets = ['mulang_vm'] + ['mulang_ext_' + name.replace('.', '_') for name in native_modules]
        run(['cmake', '--build', build, '--parallel', '4', '--target', *targets])
        sources = {}
        def copy_library(name, source):
            if BASE_SYSTEM_LIBS.match(name) or name in sources:
                return
            source = source.resolve()
            shutil.copy2(source, lib/name)
            sources[name] = source
        copy_library('libmulang_tensor.so.1', build/'tensor/libmulang_tensor.so.1')
        for name in native_modules:
            filename = 'libmulang_ext_' + name.replace('.', '_') + '.so'
            copy_library(filename, build/filename)
        compiler = os.environ.get('CXX', 'c++')
        run([compiler, '-std=c++17', '-O2', '-I'+str(ROOT/'vm/include'),
             '-DMULANG_APP_ENTRY="share/othello.mlgb"', ROOT/'vm/src/standalone_main.cpp',
             build/'libmulang_vm.a', '-L'+str(lib), '-l:libmulang_tensor.so.1', '-ldl', '-pthread',
             '-Wl,--disable-new-dtags,-rpath,$ORIGIN/lib', '-o', package/'othello'])
        # SDL's X11 backend loads these at runtime, so ldd alone cannot find them.
        config = build/'third_party/SDL/include-config-release/build_config/SDL_build_config.h'
        dynamic = re.findall(r'^#define SDL_VIDEO_DRIVER_X11_DYNAMIC\w* "([^"]+)"', config.read_text(), re.M)
        cache = subprocess.check_output(['ldconfig', '-p'], text=True)
        for name in dynamic:
            match = re.search(r'^\s*'+re.escape(name)+r'\s.*=>\s*(\S+)', cache, re.M)
            if not match:
                raise RuntimeError(f'SDL runtime library unavailable: {name}')
            copy_library(name, Path(match.group(1)))
        pending = [package/'othello', *sources.values()]
        checked = set()
        while pending:
            path = pending.pop()
            if path in checked:
                continue
            checked.add(path)
            for name, target in dependencies(path).items():
                if name not in sources and not BASE_SYSTEM_LIBS.match(name):
                    copy_library(name, target)
                    pending.append(target)
        # This plugin is optional at runtime. Do not traverse/copy proprietary
        # vendor SDK dependencies: dlopen failure makes AUTO select CPU.
        plugin = build/'tensor/libmulang_tensor_mudnn.so.1'
        optional_gpu = None
        if plugin.is_file():
            copy_library(plugin.name, plugin)
            optional_gpu = {'plugin': plugin.name, 'external_dependencies': sorted(dependencies(plugin))}
        font = Path('/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf')
        if not font.is_file():
            raise RuntimeError(f'bundled font unavailable: {font}')
        shutil.copy2(font, share/font.name)
        shutil.copy2(args.weights, share/'alphazero.pt')
        notice = (ROOT/'examples/mugame/othello/NOTICE').read_text()
        notice = notice.replace('Bundled checkpoint: weights/', 'Source checkpoint: weights/')
        notice += '\nThis application bundles the converted F32 PyTorch ZIP state_dict at share/alphazero.pt.\nThe source legacy checkpoint is not included; tensor values are unchanged.\n'
        (licenses/'alphazero-MIT.txt').write_text(notice)
        shutil.copy2(ROOT/'vm/third_party/SDL/LICENSE.txt', licenses/'SDL3.txt')
        shutil.copy2(ROOT/'vm/third_party/SDL_ttf/LICENSE.txt', licenses/'SDL3_ttf.txt')
        shutil.copy2('/usr/share/doc/fonts-dejavu-core/copyright', licenses/'DejaVu-copyright.txt')
        # Preserve the system packages' redistribution notices for copied ELF dependencies.
        owners = set()
        for source in sources.values():
            query = subprocess.run(['dpkg-query', '-S', str(source)], text=True, capture_output=True)
            if query.returncode != 0 and str(source).startswith('/usr/lib/'):
                query = subprocess.run(['dpkg-query', '-S', str(source)[4:]], text=True, capture_output=True)
            if query.returncode == 0:
                for line in query.stdout.splitlines():
                    owners.add(line.split(': /', 1)[0].split(':', 1)[0])
        for owner in owners:
            notice = Path('/usr/share/doc')/owner/'copyright'
            if notice.is_file():
                shutil.copy2(notice, licenses/(owner+'-copyright.txt'))
        (package/'README.txt').write_text(
            'Othello / AlphaZero — Linux '+platform.machine()+'\n\n'
            'Run ./othello. You play black; click a highlighted square.\n'
            'A background thread preloads weights while the splash menu stays active.\n'
            'C selects CPU, G selects GPU, Enter confirms; Esc quits during loading.\n'
            'If loading is unfinished, the menu keeps responding until weights are ready.\n'
            'Only the confirmed device is then prepared and warmed up for the game.\n'
            'R: new game. Esc: quit. Default: GPU when compatible MUSA/muDNN are\n'
            'available, otherwise CPU/OpenBLAS; 50 MCTS simulations.\n'
            'Example: OTHELLO_SIMULATIONS=12 ./othello\n\n'
            'Startup/layer timing: OTHELLO_PROFILE=1 MULANG_TENSOR_PROFILE_TRACE=1 ./othello\n'
            'OTHELLO_PROFILE_SYNC=1 adds layer barriers for diagnostic timing only.\n\n'
            'Preselect CPU: OTHELLO_DEVICE=cpu ./othello\n'
            'Preselect GPU: OTHELLO_DEVICE=musa:0 ./othello\n\n'
            'Move/copy this entire directory together. No installed Mulang compiler,\n'
            'Python, PyTorch, model download or source checkout is needed.\n'
            'The application contains its native VM runtime; share/ contains the\n'
            'precompiled game, AlphaZero weights and font; lib/ contains native\n'
            'extensions, SDL3/SDL_ttf, OpenBLAS and non-glibc library dependencies.\n'
            'Requires a compatible Linux/glibc system and an X11/XWayland desktop.\n'
            'AUTO probes the GPU/backend before uploading weights. Compatible\n'
            'MUSA/muDNN/muBLAS select GPU; missing libraries or hardware select CPU.\n'
            'Vendor drivers/SDK libraries are not bundled. Cold inference setup\n'
            'runs after the window opens; the splash and terminal show each stage.\n\n'
            'Weights: suragnair/alpha-zero-general, MIT, revision\n'
            'f1a78e0505c614205f8c60eaa82cd644a07a84b3. See licenses/alphazero-MIT.txt.\n'
            'Better Othello weights have been trained on Moore Threads S5000,\n'
            'pending open-source release.\n', encoding='utf-8')
        manifest = {'platform': platform.system(), 'architecture': platform.machine(),
                    'default_device': 'auto', 'optional_gpu_backend': optional_gpu,
                    'modules': native_modules, 'weight_sha256': hashlib.sha256(args.weights.read_bytes()).hexdigest(),
                    'libraries': {name: str(source) for name, source in sorted(sources.items())}}
        (package/'manifest.json').write_text(json.dumps(manifest, indent=2)+'\n')
        hashes = []
        for path in sorted(package.rglob('*')):
            if path.is_file():
                hashes.append(hashlib.sha256(path.read_bytes()).hexdigest()+'  '+str(path.relative_to(package)))
        (package/'SHA256SUMS').write_text('\n'.join(hashes)+'\n')
        package.rename(output)
    print(f'Packaged executable: {output}/othello', flush=True)


if __name__ == '__main__':
    main()
