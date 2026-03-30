#!/usr/bin/env python3
import os
import random
import sys


DEFAULT_SIZES = [200, 400, 800, 1200, 1600, 2000]


def parse_sizes(args):
    if not args:
        return DEFAULT_SIZES

    sizes = []
    for arg in args:
        value = int(arg)
        if value <= 0:
            raise ValueError(f"invalid matrix size: {value}")
        sizes.append(value)
    return sizes


def write_matrix(path, size, rng):
    with open(path, "w", encoding="utf-8") as f:
        f.write(f"{size}\n")
        for _ in range(size):
            row = [str(rng.randint(-10, 10)) for _ in range(size)]
            f.write(" ".join(row))
            f.write("\n")


def main():
    try:
        sizes = parse_sizes(sys.argv[1:])
    except Exception as exc:
        print(f"Generation error: {exc}")
        print("Usage: python scripts/generate_matrices.py [200 400 800 1200 1600 2000 ...]")
        return 1

    output_dir = "test_data"
    os.makedirs(output_dir, exist_ok=True)

    for size in sizes:
        rng_a = random.Random(1000 + size)
        rng_b = random.Random(2000 + size)

        file_a = os.path.join(output_dir, f"generated_{size}x{size}_a.txt")
        file_b = os.path.join(output_dir, f"generated_{size}x{size}_b.txt")

        write_matrix(file_a, size, rng_a)
        write_matrix(file_b, size, rng_b)
        print(f"Created: {file_a}")
        print(f"Created: {file_b}")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
