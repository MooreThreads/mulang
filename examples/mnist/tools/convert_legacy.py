"""One-time conversion of the former MNIST text format to a PyTorch state_dict."""
import argparse
from collections import OrderedDict
import math
import os
from pathlib import Path
import tempfile


def convert(source, destination):
    import torch

    source, destination = Path(source), Path(destination)
    if source.resolve() == destination.resolve():
        raise ValueError("source and destination must differ")
    with source.open(encoding="utf-8") as file:
        header = [file.readline().strip() for _ in range(3)]
        if header != ["MULANG-MNIST-MLP-1", "784,256,10", "sigmoid"]:
            raise ValueError("unsupported legacy model architecture or version")

        def matrix(rows, columns):
            values = []
            for _ in range(rows):
                line = file.readline()
                if not line:
                    raise ValueError("legacy model is truncated")
                row = [float(value) for value in line.strip().split(",")]
                if len(row) != columns or not all(math.isfinite(value) for value in row):
                    raise ValueError("invalid legacy model row or nonfinite weight")
                values.append(row)
            return torch.tensor(values, dtype=torch.float64)

        state = OrderedDict([
            ("fc1.weight", matrix(784, 256).T.contiguous()),
            ("fc1.bias", matrix(1, 256).reshape(256)),
            ("fc2.weight", matrix(256, 10).T.contiguous()),
            ("fc2.bias", matrix(1, 10).reshape(10)),
        ])
        if file.read():
            raise ValueError("legacy model has trailing rows")
    destination.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".convert-", dir=destination.parent) as directory:
        path = Path(directory) / "weights.pt"
        torch.save(state, path)
        os.replace(path, destination)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    convert(args.source, args.destination)
    print(f"Converted {args.source} -> {args.destination}")
