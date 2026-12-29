"""Shared integration loop for planar and spatial rigid-body tests."""

import numpy as np


def solve(system):
    blocks = system.assemble()
    matrix, rhs, _ = system.assemble_extended_system(blocks)
    return blocks, np.linalg.solve(matrix, rhs)


def advance(system, steps=1):
    for _ in range(steps):
        blocks, solution = solve(system)
        acceleration, _, _ = system.sort_results(solution)
        system.integrate_with_constraint_projection(acceleration, blocks)
