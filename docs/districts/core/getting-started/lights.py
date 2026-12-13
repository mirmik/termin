from math import pi
from termin.geombase import OrbitCamera, Rect2, Vec2, Vec3

view = Rect2(0, 0, 800, 400)
camera = OrbitCamera()
camera.azimuth = camera.elevation = 0
camera.fov_y = pi / 2
camera.target = Vec3(0, 10, 4)
camera.distance = 10

drag = camera.begin_pan(Vec2(400, 200), view)
if drag is None or not camera.pan(drag, Vec2(460, 200)):
    raise RuntimeError("Cannot pan")

for light in (Vec3(0, 5, 1), Vec3(0, 10, 4), Vec3(0, 20, 12)):
    p = camera.try_project_world_point(light, view)
    if p is None:
        raise RuntimeError("Cannot project light")
    print(round(p.screen.x), round(p.screen.y))
