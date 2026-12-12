"""
FEM (Finite Element Method) модуль для мультифизического моделирования.

Содержит инструменты для:
- Сборки и решения систем линейных уравнений методом конечных элементов
- Моделирования механических систем (стержни, балки, треугольные элементы)
- Моделирования электрических цепей (резисторы, конденсаторы, индуктивности)
- Моделирования многотельной динамики (инерции, пружины, демпферы)
- Моделирования электромеханических систем (двигатели постоянного тока)
"""

# Базовые классы для сборки систем
from .assembler import (
    Variable,
    Contribution,
    Constraint,
    MatrixAssembler,
    BilinearContribution,
    LoadContribution,
    ConstraintContribution,
    LagrangeConstraint,
)

# Механические элементы
from .mechanic import (
    BarElement,
    BeamElement2D,
    DistributedLoad,
    Triangle3Node,
    BodyForce,
)
from .electromechanic_2 import DCMotor


__all__ = [
    # Assembler
    'Variable',
    'Contribution',
    'Constraint',
    'MatrixAssembler',
    'BilinearContribution',
    'LoadContribution',
    'ConstraintContribution',
    'LagrangeConstraint',
    
    # Mechanic
    'BarElement',
    'BeamElement2D',
    'DistributedLoad',
    'Triangle3Node',
    'BodyForce',
    
    # Electromechanical
    'DCMotor',
]
