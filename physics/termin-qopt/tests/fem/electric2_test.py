import numpy as np
from numpy.testing import assert_allclose

from termin.fem.dynamic_assembler import DynamicMatrixAssembler
from termin.fem.electrical_2 import (
    Capacitor,
    CurrentSource,
    ElectricalNode,
    Ground,
    Inductor,
    Resistor,
    VoltageSource,
)


def _solve(system):
    blocks = system.assemble_electric_domain()
    matrix, rhs, variables = system.assemble_extended_system_for_electric(blocks)
    system.upload_solution(variables, np.linalg.solve(matrix, rhs))


def test_voltage_source_supplies_resistor_current_without_ground_leakage():
    system = DynamicMatrixAssembler()
    high, low = ElectricalNode("high"), ElectricalNode("low")
    high.set_value(11.)
    low.set_value(15.)
    source = VoltageSource(high, low, 5., system)
    Resistor(high, low, 10., system)
    ground = Ground(low, system)
    assert set(system.index_map_by_tag("voltage")) == {high, low}

    _solve(system)
    assert_allclose(high.get_voltage(), [5.])
    assert_allclose(low.get_voltage(), [0.], atol=1e-12)
    assert_allclose(source.i.value, [0.5])
    assert_allclose(ground.lmbd.value, [0.], atol=1e-12)


def test_current_source_sets_resistor_voltage():
    system = DynamicMatrixAssembler()
    high, low = ElectricalNode("high"), ElectricalNode("low")
    CurrentSource(high, low, 2., system)
    Resistor(high, low, 5., system)
    Ground(low, system)
    _solve(system)
    assert_allclose(high.get_voltage(), [10.])
    assert_allclose(low.get_voltage(), [0.], atol=1e-12)


def test_rc_charging_voltage_and_source_current():
    system = DynamicMatrixAssembler()
    system.time_step = 0.01
    high, mid, low = ElectricalNode("high"), ElectricalNode("mid"), ElectricalNode("low")
    source = VoltageSource(high, low, 5., system)
    Resistor(high, mid, 10., system)
    capacitor = Capacitor(mid, low, 0.1, system)
    Ground(low, system)

    # RC = 1 s. The source current decays as the capacitor charges.
    for step in range(50):
        _solve(system)
        decay = np.exp(-step * system.time_step)
        assert_allclose(capacitor.voltage_difference(), [5. * (1. - decay)], atol=0.1)
        assert_allclose(source.i.value, [0.5 * decay], atol=0.01)
        capacitor.finish_timestep()


def test_rl_current_rises_towards_the_resistive_limit():
    system = DynamicMatrixAssembler()
    system.time_step = 0.01
    high, mid, low = ElectricalNode("high"), ElectricalNode("mid"), ElectricalNode("low")
    VoltageSource(high, low, 10., system)
    inductor = Inductor(high, mid, 10., system)
    Resistor(mid, low, 100., system)
    Ground(low, system)

    # L/R = 0.1 s, final current = 10 V / 100 ohm.
    for step in range(50):
        _solve(system)
        expected = 0.1 * (1. - np.exp(-10. * step * system.time_step))
        assert_allclose(inductor.current(), [expected], atol=0.01)
        assert_allclose(high.get_voltage(), [10.])
        assert_allclose(low.get_voltage(), [0.], atol=1e-12)
        inductor.finish_timestep()
