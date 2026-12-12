import termin.fem as fem
from termin.fem.electromechanic_2 import DCMotor


def test_public_api_exports_declared_types():
    assert set(fem.__all__) <= vars(fem).keys()
    assert fem.DCMotor is DCMotor
