from termin.fem.assembler import Contribution
from termin.fem.electrical_2 import CurrentVariable


class DCMotor(Contribution):
    """
    Идеальный электродвигатель постоянного тока:

        Электрическая сторона:
            V1 - V2 = k_e * omega

        Механическая сторона:
            torque = k_t * i_motor

        Где:
            i_motor — ток, протекающий через двигатель
            omega   — угловая скорость в механическом домене
    """

    def __init__(self, node1, node2, connected_body, k_e=0.1, k_t=0.1, assembler=None):
        """
        Args:
            node1, node2:   электрические узлы
            connected_body: плоское тело с переменной acceleration_var (ax, ay, alpha)
            k_e:            коэффициент обратной ЭДС (вольт на рад/с)
            k_t:            коэффициент момента (ньютон-метр на ампер)
        """
        self.node1 = node1
        self.node2 = node2
        self.connected_body = connected_body
        self.k_e = float(k_e)
        self.k_t = float(k_t)

        self.i = CurrentVariable("i_motor")
        super().__init__(
            [node1, node2, self.i, connected_body.acceleration_var],
            domain="electromechanical",
            assembler=assembler,
        )

    def contribute(self, matrices, index_maps):
        v1 = index_maps["voltage"][self.node1][0]
        v2 = index_maps["voltage"][self.node2][0]
        i = index_maps["current"][self.i][0]
        angular = index_maps["acceleration"][self.connected_body.acceleration_var][2]

        # V1 - V2 = k_e * omega. Транспонированный блок даёт токи в узлах.
        H = matrices["electric_holonomic"]
        H[i, v1] += 1.0
        H[i, v2] -= 1.0
        matrices["electromechanic_coupling_damping"][angular, i] += self.k_e

        # В левой части уравнения вращения стоит J * alpha - k_t * i.
        matrices["electromechanic_coupling"][angular, i] -= self.k_t

    def contribute_for_constraints_correction(self, matrices, index_maps):
        self.contribute(matrices, index_maps)
