import pytest

import termin.fem as fem
from termin.fem.electromechanic_2 import DCMotor


def test_public_api_exports_declared_types():
    assert set(fem.__all__) <= vars(fem).keys()
    assert fem.DCMotor is DCMotor


def test_foreign_variable_is_rejected_by_name():
    owner = fem.MatrixAssembler()
    other = fem.MatrixAssembler()
    end = owner.add_variable("end")
    with pytest.raises(ValueError, match="end"):
        other.add_contribution(fem.LoadContribution(end, [1.0]))
    assert other.total_dofs() == 0
    assert owner.total_dofs() == 1
