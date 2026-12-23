"""Optional interoperability tests; PyTorch is used only as an independent oracle."""
import argparse
import collections
import ctypes as c
import importlib.util
import json
import os
from pathlib import Path
import pickle
import subprocess
import sys
import tempfile
import zipfile


class CheckpointApi(c.Structure):
    pass


class Backend(c.Structure):
    _fields_ = [("version", c.c_uint32), ("size", c.c_uint32),
                ("name", c.c_char_p), ("caps", c.c_uint64),
                ("layout", c.c_void_p), ("execute", c.c_void_p),
                ("info", c.c_void_p), ("release", c.c_void_p),
                ("checkpoint", c.POINTER(CheckpointApi))]


class Request(c.Structure):
    _fields_ = [("size", c.c_uint32), ("op", c.c_uint32), ("tensor", c.c_void_p),
                ("data", c.c_void_p), ("data_size", c.c_uint64),
                ("path", c.c_char_p), ("path_size", c.c_uint64), ("index", c.c_int64)]


class Info(c.Structure):
    _fields_ = [("data", c.c_void_p), ("size", c.c_uint64), ("integer", c.c_int64)]


CheckpointApi._fields_ = [
    ("size", c.c_uint32),
    ("execute", c.CFUNCTYPE(c.c_uint32, c.POINTER(Request), c.POINTER(c.c_void_p), c.c_void_p)),
    ("info", c.CFUNCTYPE(c.POINTER(Info), c.c_void_p)),
    ("release", c.CFUNCTYPE(None, c.c_void_p)),
]


class Checkpoints:
    def __init__(self, path):
        self.library = c.CDLL(str(path))
        self.library.mulang_tensor_backend_v1.restype = c.POINTER(Backend)
        self.api = self.library.mulang_tensor_backend_v1().contents.checkpoint.contents

    def call(self, operation, path=None, data=b""):
        buffer = c.create_string_buffer(data)
        name = os.fsencode(path) if path else None
        request = Request(c.sizeof(Request), operation, None, c.cast(buffer, c.c_void_p),
                          len(data), name, len(name) if name else 0, 0)
        result = c.c_void_p()
        error = c.create_string_buffer(512)
        status = self.api.execute(c.byref(request), c.byref(result), error)
        if status:
            assert not result.value
            raise ValueError(error.value.decode())
        try:
            info = self.api.info(result).contents
            return c.string_at(info.data, info.size)
        finally:
            self.api.release(result)

    def round_trip(self, source, output):
        self.call(6, output, self.call(7, source))


def native_interop(torch, api, directory):
    base = torch.arange(24, dtype=torch.float64).reshape(4, 6)
    state = collections.OrderedDict([
        ("fc1.weight", base.T), ("offset", base[1:, 1:4]),
        ("expand", base[0:1].expand(3, 6)), ("empty", torch.empty((0, 3))),
        ("count", torch.tensor(9007199254740993)),
        ("flag", torch.tensor([True, False])), ("scalar", torch.tensor(2.5)),
        ("特殊键", torch.tensor([float("nan"), float("inf"), -float("inf")]))])
    state._metadata = collections.OrderedDict([("", {"version": 1})])
    for protocol in (2, 3, 4, 5):
        source = directory / f"torch-{protocol}.pt"
        output = directory / f"mulang-{protocol}.pt"
        torch.save(state, source, pickle_protocol=protocol)
        api.round_trip(source, output)
        restored = torch.load(output, weights_only=True, map_location="cpu")
        assert list(restored) == list(state)
        for name in state:
            torch.testing.assert_close(restored[name], state[name], rtol=0, atol=0, equal_nan=True)
    # PyTorch's storage IDs follow first occurrence of an untyped storage.
    widths = {}
    storage_ids = {}
    for tensor in state.values():
        identity = tensor.untyped_storage()._cdata
        key = storage_ids.setdefault(identity, str(len(storage_ids)))
        widths[key] = tensor.element_size()
    big = directory / "big-endian.pt"
    with zipfile.ZipFile(directory / "torch-2.pt") as source, zipfile.ZipFile(big, "w") as output:
        for name in source.namelist():
            data = source.read(name)
            if name.endswith("/byteorder"):
                data = b"big"
            elif "/data/" in name:
                width = widths[name.rsplit("/", 1)[1]]
                data = b"".join(data[i:i + width][::-1] for i in range(0, len(data), width))
            output.writestr(name, data)
    output = directory / "from-big.pt"
    api.round_trip(big, output)
    restored = torch.load(output, weights_only=True)
    for name in state:
        torch.testing.assert_close(restored[name], state[name], rtol=0, atol=0, equal_nan=True)
    empty = directory / "empty.pt"
    torch.save({}, empty)
    api.round_trip(empty, output)
    assert torch.load(output, weights_only=True) == {}
    print("PASS PyTorch protocols 2/3/4/5, metadata, views, endian conversion and exact values")


def rejected_inputs(torch, api, directory):
    marker = directory / "must-not-execute"

    class Unsafe:
        def __reduce__(self):
            return os.system, (f"touch {marker}",)

    bad = directory / "unsafe.pt"
    with zipfile.ZipFile(bad, "w") as archive:
        archive.writestr("archive/data.pkl", pickle.dumps({"weight": Unsafe()}, protocol=2))
        archive.writestr("archive/version", "3\n")
    try:
        api.call(7, bad)
        raise AssertionError("unsafe checkpoint accepted")
    except ValueError as error:
        assert "unsupported checkpoint pickle global" in str(error)
    assert not marker.exists()
    for state, diagnostic in [({"half": torch.ones(2, dtype=torch.float16)}, "unsupported"),
                              ({"not_a_tensor": 3}, "dense Tensors")]:
        torch.save(state, bad)
        try:
            api.call(7, bad)
            raise AssertionError("unsupported checkpoint accepted")
        except ValueError as error:
            assert diagnostic in str(error), str(error)
    storage = torch.ones(4, dtype=torch.float64)._typed_storage()

    class BadView:
        def __reduce__(self):
            return torch._utils._rebuild_tensor_v2, (storage, 99, (2, 2), (2, 1), False, collections.OrderedDict())

    torch.save({"bad": BadView()}, bad)
    try:
        api.call(7, bad)
        raise AssertionError("out-of-bounds checkpoint accepted")
    except ValueError as error:
        assert "storage bounds" in str(error)
    print("PASS unsupported pickle objects/dtypes and invalid storage bounds are rejected")


def model_interop(torch, directory, root, vm, cli):
    torch.manual_seed(42)

    class Network(torch.nn.Module):
        def __init__(self):
            super().__init__()
            self.fc1 = torch.nn.Linear(784, 256)
            self.fc2 = torch.nn.Linear(256, 10)

        def forward(self, value):
            return self.fc2(torch.sigmoid(self.fc1(value)))

    reference = Network()
    source = directory / "pytorch-model.pt"
    output = directory / "mulang-model.pt"
    torch.save(reference.state_dict(), source)
    script = directory / "interop.ms"
    script.write_text(f'''
import digits.model as model;
import std.tensor as tensor;
val classifier=model.load({json.dumps(str(source))});
val values=new Array[Double](784,0.0);values[0]=0.25;values[783]=0.75;
val prediction=model.predict(classifier,values,0);
print(prediction.digit);print(prediction.probabilities);
tensor.save(model.state_dict(classifier),{json.dumps(str(output))});
''')
    env = dict(os.environ, MULANG_HOME=str(root), MULANG_VM_QUIET="1",
               MULANG_CLASSPATH=f"{root / 'examples/mnist/src'}:{root / 'stdlib'}",
               MULANG_GC_OLD_MAX_BYTES="536870912")
    artifact = directory / "interop.mlgb"
    compiled = subprocess.run([str(vm), str(cli), "--write-bytecode", str(artifact), str(script)],
                              env=env, capture_output=True, text=True)
    assert compiled.returncode == 0, compiled.stdout + compiled.stderr
    result = subprocess.run([str(vm), str(artifact)], env=env, capture_output=True, text=True)
    assert result.returncode == 0, result.stdout + result.stderr
    digit, probabilities = result.stdout.strip().splitlines()
    weights = torch.load(output, map_location="cpu", weights_only=True)
    reference.double()
    assert list(weights) == list(reference.state_dict())
    for name, tensor in reference.state_dict().items():
        assert torch.equal(weights[name], tensor), name
    restored = Network().double()
    restored.load_state_dict(weights, strict=True)
    value = torch.zeros((1, 784), dtype=torch.float64)
    value[0, 0] = 0.25
    value[0, 783] = 0.75
    with torch.no_grad():
        expected = reference(value)
        torch.testing.assert_close(restored(value), expected, rtol=0, atol=0)
        torch.testing.assert_close(torch.tensor(json.loads(probabilities), dtype=torch.float64),
                                   expected.softmax(dim=1)[0], rtol=0, atol=1e-12)
        assert int(digit) == int(expected.argmax())
    print("PASS PyTorch float32 -> Mulang float64 -> PyTorch MNIST weights, layout and predictions")
    # The migration tool preserves the existing trained text weights as F64.
    legacy = directory / "legacy.txt"
    with legacy.open("w") as file:
        file.write("MULANG-MNIST-MLP-1\n784,256,10\nsigmoid\n")
        for value in (reference.fc1.weight.T, reference.fc1.bias.reshape(1, -1),
                      reference.fc2.weight.T, reference.fc2.bias.reshape(1, -1)):
            for row in value.detach().tolist():
                file.write(",".join(format(number, ".17g") for number in row) + "\n")
    spec = importlib.util.spec_from_file_location("convert_legacy", root / "examples/mnist/tools/convert_legacy.py")
    converter = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(converter)
    migrated = directory / "migrated.pt"
    converter.convert(legacy, migrated)
    state = torch.load(migrated, weights_only=True)
    for name, value in reference.state_dict().items():
        assert torch.equal(state[name], value), name
    print("PASS legacy trained weights migrate without numeric loss")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("library", type=Path)
    parser.add_argument("--root", type=Path)
    parser.add_argument("--vm", type=Path)
    parser.add_argument("--cli", type=Path)
    args = parser.parse_args()
    if importlib.util.find_spec("torch") is None:
        print("SKIP: optional PyTorch interoperability oracle is not installed")
        return 77
    if args.root and (not args.vm.is_file() or not args.cli.is_file()):
        print("SKIP: build the Mulang toolchain before the model interoperability test")
        return 77
    import torch
    with tempfile.TemporaryDirectory(prefix="mulang-pytorch-") as path:
        directory = Path(path)
        if args.root:
            model_interop(torch, directory, args.root.resolve(), args.vm.resolve(), args.cli.resolve())
        else:
            api = Checkpoints(args.library)
            native_interop(torch, api, directory)
            rejected_inputs(torch, api, directory)
    return 0


if __name__ == "__main__":
    sys.exit(main())
