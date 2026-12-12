from math import isclose

from termin.ga201.line import Line2
from termin.ga201.join import join_point_point, meet
from termin.ga201.point import Point2


def test_parameter_is_signed_distance_from_foot_of_perpendicular():
    line = Line2(3, 4, -10)
    foot = line.parameter_point(0)
    assert isclose(foot.x, 1.2) and isclose(foot.y, 1.6)
    p = line.parameter_point(5)
    assert isclose(p.x, -2.8) and isclose(p.y, 4.6)


def test_parallel_lines_meet_at_infinity():
    first = join_point_point(Point2(0, 1), Point2(4, 1))
    other = join_point_point(Point2(0, 3), Point2(4, 3))
    horizon = meet(first, other)
    assert horizon.is_infinite()
    assert horizon.x != 0 and horizon.y == 0
