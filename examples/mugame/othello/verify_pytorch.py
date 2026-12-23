#!/usr/bin/env python3
"""Optional independent oracle: original network stages and MCTS visit counts."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
from types import SimpleNamespace


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, required=True, help='alpha-zero-general checkout')
    parser.add_argument('--model', type=Path, required=True)
    parser.add_argument('--simulations', type=int, default=12)
    parser.add_argument('--device', default='auto', help='cpu, auto or musa:INDEX')
    parser.add_argument('--no-compile', action='store_true', help='use the existing inference bytecode')
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[3]
    sys.path.insert(0, str(args.source.resolve()))
    import numpy as np
    import torch
    import torch.nn.functional as F
    from othello.OthelloGame import OthelloGame
    from othello.pytorch.OthelloNNet import OthelloNNet
    from MCTS import MCTS
    torch.set_num_threads(1)
    game = OthelloGame(8)
    net = OthelloNNet(game, SimpleNamespace(num_channels=512, dropout=0.3))
    original = torch.load(args.source / 'pretrained_models/othello/pytorch/8x8_100checkpoints_best.pth.tar',
                          map_location='cpu', weights_only=True)['state_dict']
    migrated = torch.load(args.model, map_location='cpu', weights_only=True)
    assert len(migrated) == 40
    for key in migrated:
        torch.testing.assert_close(migrated[key], original[key], rtol=0, atol=0)
    net.load_state_dict(original)
    net.eval()
    opening = -game.getInitBoard()  # Mulang's preserved opening orientation.
    middle = opening.copy()
    for _ in range(20):
        action = int(np.flatnonzero(game.getValidMoves(middle, 1))[0])
        middle, player = game.getNextState(middle, 1, action)
        middle = game.getCanonicalForm(middle, player)
    forced_pass = np.ones((8, 8), dtype=int)
    forced_pass[0, 0] = forced_pass[0, 7] = 0
    forced_pass[0, 1] = forced_pass[0, 6] = -1
    forced_pass = -forced_pass  # Side to move is blocked; opponent has two moves.

    class Predictor:
        def predict(self, board):
            with torch.no_grad():
                policy, value = net(torch.tensor(board.copy(), dtype=torch.float32).unsqueeze(0))
            return policy.exp().numpy()[0], value.numpy()[0]

    env = dict(os.environ, OPENBLAS_NUM_THREADS='1', OTHELLO_DEVICE=args.device, MULANG_GC_OLD_MAX_BYTES='536870912')
    bytecode = root / 'build/mugame/othello_infer.mlgb'
    bytecode.parent.mkdir(parents=True, exist_ok=True)
    if not args.no_compile:
        subprocess.run([str(root / 'bin/mlc'), '--write-bytecode', str(bytecode),
                        str(root / 'examples/mugame/othello_infer.ms')], check=True,
                       env=dict(env, MULANG_CLASSPATH=f'{root}/examples/mugame:{root}/stdlib'))
    with tempfile.TemporaryDirectory(prefix='mulang-othello-parity-') as directory:
        for name, board in [('opening', opening), ('middle', middle), ('forced-pass', forced_pass)]:
            trace = Path(directory) / f'{name}.pt'
            digits = ''.join('0' if v == 0 else '1' if v == 1 else '2' for v in board.flat)
            start = time.perf_counter()
            result = subprocess.run([str(root / 'build/vm/mulang-vm'), str(bytecode), str(args.model.resolve()),
                                     str(args.simulations), digits, '1', str(trace)],
                                    check=True, text=True, capture_output=True, env=env)
            elapsed = time.perf_counter() - start
            native = json.loads(result.stdout)
            stages = torch.load(trace, map_location='cpu', weights_only=True)
            with torch.no_grad():
                x = torch.tensor(board.copy(), dtype=torch.float32).reshape(1, 1, 8, 8)
                for i in range(1, 5):
                    x = F.relu(getattr(net, f'bn{i}')(getattr(net, f'conv{i}')(x)))
                    torch.testing.assert_close(stages[f'conv{i}'], x, rtol=2e-4, atol=1e-5)
                x = x.flatten(1)
                for i in range(1, 3):
                    x = F.relu(getattr(net, f'fc_bn{i}')(getattr(net, f'fc{i}')(x)))
                    torch.testing.assert_close(stages[f'fc{i}'], x, rtol=2e-4, atol=1e-5)
                policy, value = net(torch.tensor(board.copy(), dtype=torch.float32).unsqueeze(0))
                torch.testing.assert_close(stages['policy'], policy.exp(), rtol=2e-4, atol=2e-6)
                torch.testing.assert_close(stages['value'], value, rtol=2e-4, atol=2e-6)
            reference = MCTS(game, Predictor(), SimpleNamespace(numMCTSSims=args.simulations, cpuct=1.0))
            reference.getActionProb(board)
            key = game.stringRepresentation(board)
            visits = [reference.Nsa.get((key, a), 0) for a in range(65)]
            assert native['visits'] == visits, (name, native['visits'], visits)
            assert game.getValidMoves(board, 1)[native['action']]
            assert visits[native['action']] == max(visits)
            assert abs(native['value'] - value.item()) < 6e-6, (name, native['value'], value.item())
            print(f'PASS {name}: 8 stages, policy/value and {args.simulations} MCTS simulations; native {args.device} {elapsed:.3f}s')
    print(f'PASS all 40 weight tensors preserved exactly; native {args.device} inference matches upstream')


if __name__ == '__main__':
    main()
