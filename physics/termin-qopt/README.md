# termin-qopt

`termin-qopt` is Termin's solver-neutral dense quadratic-optimization
foundation. Its public C++ API contains no Eigen types. Eigen remains a private
backend dependency.

Equality QPs with no equality rows operate directly in the full variable
space. For a numerically full-rank positive-definite Hessian, the scoped
factorization cache can use Cholesky. A subsequent hinted active-set solve
or a batch of equality solves can reuse that factor when its symmetric
coefficients match exactly. The numerical rank certificate depends on the
requested tolerance. Each solve checks its own residuals, and the spectral
path handles singular and indefinite systems. For a singular reduced Hessian,
the solver compares the Euclidean norm of the gradient projected onto the
entire zero-curvature subspace with the gradient tolerance. This keeps the
descent test independent of the chosen eigenbasis within that subspace.

## Native API

- caller-owned dense vector and matrix views;
- deterministic dense block assembly;
- equality-constrained convex QP;
- active-set convex QP with equalities, inequalities and variable bounds;
- QR/SVD nullspace basis and projector helpers;
- strict lexicographic `HierarchicalQpSolver` levels.

It deliberately contains no rigid bodies, contacts, motors, integration or
scene components. Those live in `termin-physics-qopt`. The solver-neutral
articulation tree and [task-based controllers](../../docs/models/tasks.md)
live in `termin-robotics`.

```text
termin-qopt
    ↑                 ↑
termin-robotics   termin-physics-qopt
    ↑                 ↑
task control      physical simulation
```

The language-neutral QP/HQP oracle is
[`tests/oracle/solver_oracle.json`](tests/oracle/solver_oracle.json). The
legacy Python `termin.fem`, `termin.linalg` and `termin.robot` namespaces remain
in this distribution as research/reference implementations. Native runtime
physics does not import them.

[Сборка матриц и кэш разложения](../../docs/models/assembly.md) ·
[Квадратичная задача и диагностика](../../docs/models/qp.md) ·
[Иерархия целей](../../docs/models/hierarchy.md)
