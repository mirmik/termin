"""Fjord, bridges and arcologies for the Termin ident. Y up, camera looks along +Z."""

from math import cos, sin, pi, tau

import numpy as np


ROCK, GLASS, PEARL, GOLD, DARK, LIGHT, PINE, MOSS, FALL, RAIL, TRAIN = range(11)
VIADUCT = ((3.0, 169.0), (60.0, 39.0), 17.0, 3.2, 12, 8.0)
CASCADES = ((-37.1, 50.2, 111.0, 1.35), (46.0, 11.1, 93.0, 1.41))
SPRAYS = ((-38.3, 50.35, 111.2, 0.64), (-36.5, 50.0, 111.1, 0.35))


def track(start, end, bow, t):
    a, b = np.array(start), np.array(end)
    side = unit(np.array([(b - a)[1], -(b - a)[0]]))
    return a + (b - a) * t[..., None] + side * bow * np.sin(t[..., None] * np.pi), side


def headlight(t):
    start, end, height, _, _, bow = VIADUCT
    q, _ = track(start, end, bow, np.asarray(t))
    return q[0], height + 0.96, q[1]


def unit(v):
    return v / np.maximum(np.linalg.norm(v, axis=-1, keepdims=True), 1e-8)


def xyz(x, y, z):
    return np.stack(np.broadcast_arrays(x, y, z), axis=-1)


def field(x, z, seed):
    """Continuous random values at the grid corners, in [-1, 1]."""
    ix, iz = np.floor(x), np.floor(z)
    u, v = x - ix, z - iz
    u, v = u * u * (3 - 2 * u), v * v * (3 - 2 * v)

    def at(a, b):
        return 2 * np.mod(np.sin(a * 127.1 + b * 311.7 + seed * 37.28) * 43758.5453, 1) - 1

    return (at(ix, iz) * (1 - u) + at(ix + 1, iz) * u) * (1 - v) + (
        at(ix, iz + 1) * (1 - u) + at(ix + 1, iz + 1) * u
    ) * v


class Model:
    def __init__(self):
        self.rng = np.random.default_rng(4137)
        self.parts = []
        self.forest = []

    def grid(self, pos, mat, wire=1.0, *, uv=None, faceted=False, seam=False, seed=None):
        """One or more rectangular patches. Opposite diagonal edges are paired in the shader."""
        p = np.asarray(pos, np.float32)
        rows, cols = p.shape[-3:-1]
        p = p.reshape(-1, rows, cols, 3)
        count = len(p)
        if uv is None:
            uv = np.stack(np.meshgrid(np.linspace(0, 1, cols), np.linspace(0, 1, rows)), axis=-1)
        v = np.empty((count, rows, cols, 11), dtype=np.float32)
        v[..., :3] = p
        n = unit(np.cross(np.gradient(p, axis=1), np.gradient(p, axis=2)))
        if seam:
            n[:, :, 0] = n[:, :, -1] = unit(n[:, :, 0] + n[:, :, -1])
        v[..., 3:6] = n
        v[..., 6:8] = uv
        v[..., 8] = mat
        v[..., 9] = self.rng.random((count, 1, 1)) if seed is None else seed
        v[..., 10] = wire
        # Both triangles begin at the corner opposite the diagonal.
        a = v[:, :-1, :-1]
        b = v[:, 1:, :-1]
        c = v[:, 1:, 1:]
        d = v[:, :-1, 1:]
        tris = np.stack([a, b, d, c, d, b], axis=3).reshape(-1, 3, 11)
        if faceted:
            edge = tris[:, 1:, :3] - tris[:, :1, :3]
            tris[:, :, 3:6] = unit(np.cross(edge[:, 0], edge[:, 1]))[:, None]
        self.parts.append(tris.reshape(-1, 11))

    def lathe(self, x, z, profile, mat, slices=24, wire=1.0, *, oval=1.0, ribs=0.0, seed=None):
        """Turn a radial profile into a fluted, slightly elliptical shell."""
        h, r = np.array(profile).T[:, :, None]
        a = np.linspace(0.0, tau, slices + 1)[None, :]
        r = r * (1.0 + ribs * np.cos(8 * a))
        self.grid(
            xyz(x + r * np.cos(a), h, z + oval * r * np.sin(a)), mat, wire, seam=True, seed=seed
        )

    def tube(self, path, radius, mat, wire=0.5, sides=6, *, axis=(0.0, 1.0, 0.0)):
        """An extruded rail. Accepts a batch of paths of equal length."""
        path = np.asarray(path)
        radial = np.linspace(0.0, tau, sides + 1)
        d = unit(np.gradient(path, axis=-2))
        u = unit(np.cross(d, np.asarray(axis)))
        v = np.cross(d, u)
        section = (
            np.cos(radial)[:, None] * u[..., None, :] + np.sin(radial)[:, None] * v[..., None, :]
        )
        self.grid(
            path[..., None, :] + section * np.asarray(radius)[..., None, None], mat, wire, seam=True
        )

    def peak(self, x, z, h, radius, *, base=-2.0, shift=0.0, detail=1.0, rough=0.18, depth=1.0):
        """Irregular alpine faces with long ridges, scree and broken stone."""
        sections = max(12, int(66 * detail))
        rings = max(7, int(34 * detail))
        a, t = np.meshgrid(np.linspace(0, tau, sections + 1), np.linspace(0.0, 1.0, rings + 1))
        seed = self.rng.uniform(0.0, 100.0)
        jitter = self.rng.uniform(-1, 1, t.shape)
        jitter[:, -1] = jitter[:, 0]
        t += 0.32 * jitter / rings * np.sin(t * pi)
        a += 0.31 * jitter * tau / sections + 0.15 * np.sin(5 * t + seed)
        u, v = np.sin(a), np.cos(a)
        flutes = 0.95 + rough * (
            np.cos(5 * a + seed) + 0.36 * np.sin(12 * a) + 0.38 * np.sin(18 * a + seed)
        )
        rock = 0.0
        for j in range(5):
            f = 2.0**j
            rock += (
                1 - abs(field((2 * u + t * 0.66) * f, (2 * v + t * 1.7) * f, seed + j)) - 0.58
            ) / f**0.76
        taper = (1 - t) ** 0.82
        r = radius * np.maximum(0.11, flutes + rough * (1.9 * rock + 0.15 * jitter)) * taper
        top = h * (t + 0.17 * rock * np.sin(t * pi))
        p = xyz(x + r * u + shift * t, base + top, z + r * v * depth + shift * 0.18 * t)
        self.grid(p, ROCK, 0.8, seam=True)
        return p

    def shelf(self, x, z, w, h, depth, *, bottom=-3.0, float_rock=False, trees=0, size=1.0):
        """Terraced islands. Suspended rocks taper to a jagged keel."""
        profile = (
            [(0.0, 0.04), (0.16, 0.37), (0.57, 0.76), (0.83, 0.91), (1.0, 1.0)]
            if float_rock
            else [(0.0, 1.24), (0.24, 1.08), (0.58, 0.96), (0.87, 0.92), (1.0, 0.82)]
        )
        profile += [(1.025, 0.67), (1.03, 0.31), (1.04, 0.003)]
        a = np.linspace(0, tau, 39)[None, :]
        t, r = np.array(profile).T[:, :, None]
        ph = self.rng.random() * tau
        d = np.sin(a * 5 + ph) * 0.07 + np.sin(a * 9 + ph * 3) * 0.07 + np.sin(a * 12 + ph) * 0.05
        rr = r * (1 + d + 0.1 * field(t * 3 + np.cos(a) * 7, np.sin(a) * 7 + t, ph))
        y = bottom + h * (
            t
            + 0.05 * np.sin(a * 9 + ph) * r
            + 0.07 * r * field(np.cos(a) * 5, np.sin(a) * 5 + t * 3, ph)
        )
        p = xyz(x + w * rr * np.sin(a), y, z + depth * rr * np.cos(a))
        if float_rock:
            # Jagged undersides with one long off-centre, broken keel.
            p[..., 0] += w * (0.45 * (1.0 - t) ** 2 + 0.067 * np.sin(6 * a + t * 3.1))
            p[..., 1] += h * (1.0 - t) * (0.11 * np.sin(a * 7.0 + t) + 0.096 * np.sin(a * 11.0 + t))
        self.grid(p[:6], ROCK, 0.85, faceted=True)
        self.grid(p[5:], MOSS, 0.7, seam=True)
        if trees:
            th = self.rng.uniform(0, tau, trees)
            radius = np.sqrt(self.rng.uniform(0.09, 0.49, trees))
            self.plant(
                x + w * radius * np.cos(th),
                bottom + h * 0.98,
                z + depth * radius * np.sin(th),
                size * self.rng.uniform(0.45, 1.7, trees),
            )

    def plant(self, x, y, z, height):
        self.forest.append(np.column_stack(np.broadcast_arrays(x, y, z, height)))

    def pines(self):
        # A tapered bole and folded, downward-sweeping boughs in a golden spiral.
        trees = np.concatenate(self.forest)
        rng = np.random.default_rng(907)
        for group in np.array_split(trees, max(1, len(trees) // 440)):
            x, y, z, h = group.T[:, :, None, None]
            phase = rng.uniform(0, tau, x.shape)
            levels = np.array([-0.10, 0.65, 1.0])[:, None]
            radii = np.array([0.017, 0.009, 0.001])[:, None]
            theta = np.linspace(0, tau, 6) + phase
            self.grid(
                xyz(x + h * radii * np.cos(theta), y + h * levels, z + h * radii * np.sin(theta)),
                PINE,
                0.49,
                faceted=True,
            )
            count = 43
            k = np.arange(count)[None, :]
            v = 0.15 + 0.851 * (k + rng.uniform(-0.35, 0.35, (len(x), count))) / count
            a = 2.4 * k + phase[:, 0] + rng.uniform(-0.31, 0.31, v.shape)
            length = (0.045 + 0.168 * (1.0 - v)) * rng.uniform(0.61, 1.22, v.shape)
            for i in range(2):
                across = np.array([-0.41, 0.0, 0.39]) * (1.0 - 0.41 * i)
                fold = np.array([-0.35, 0.15, -0.29]) + i * 0.27
                loc = np.array([0.0, 0.62, 1.0])[:, None]
                spread = np.array([0.26, 1.0, 0.04])[:, None]
                wave = np.array([0.13, -0.227, -0.304 + i * 0.42])[:, None]
                scale = length[..., None, None] * (1.0 - i * 0.26)
                along = loc * scale
                side = across * spread * scale
                theta = a[..., None, None] + 0.16 * i
                bx = x[:, None] + h[:, None] * (along * np.cos(theta) - side * np.sin(theta))
                by = y[:, None] + h[:, None] * (v[..., None, None] + scale * (wave + fold * spread))
                bz = z[:, None] + h[:, None] * (along * np.sin(theta) + side * np.cos(theta))
                self.grid(xyz(bx, by, bz), PINE, 0.51 if i == 0 else 0.19, faceted=True)

    def terrain(self):
        # A valley floor of irregular triangles. Keep its silhouette coarse
        # enough to read as a network before the stone is revealed.
        for side in (-1, 1):
            t, v = np.meshgrid(np.linspace(0, 1, 75), np.linspace(0.0, 1.0, 234))
            t = t + self.rng.uniform(-0.005, 0.005, t.shape)
            v = v + self.rng.uniform(-0.002, 0.002, t.shape)
            z = -44 + v * 258
            bank = 13 + 28 * v + 5 * np.sin(0.055 * z + side * 0.4) + 3 * np.sin(0.103 * z - 1)
            if side > 0:
                bank += 15 * np.exp(-(((z - 91) / 24) ** 2)) - 25 * np.exp(-(((z - 154) / 35) ** 2))
            x = side * (bank - 5 + t * 85)
            relief = sum(
                field(x * f, z * f, side + 5 * j) * a
                for j, (f, a) in enumerate(
                    ((0.043, 4.0), (0.115, 2.0), (0.25, 1.3), (0.5, 0.61), (1.0, 0.34))
                )
            )
            y = -3.1 + 44 * t + relief + 11 * np.sin(z * 0.068) * t
            if side > 0:
                y -= np.exp(-(((z - 138) / 56) ** 2)) * t * 23
            self.grid(xyz(x, y, z), ROCK, 0.91)
            indices = np.where(
                (y > 0.65) & (y < 19.0) & (self.rng.random(t.shape) < 0.195) & (z < 170)
            )
            self.plant(
                x[indices],
                y[indices] - 0.25,
                z[indices],
                np.clip(self.rng.lognormal(0.72, 0.57, len(indices[0])), 0.6, 7.4),
            )
        for args in [
            (-98, 151, 81, 43),
            (-109, 188, 64, 50),
            (-79, 176, 62, 52),
            (-67, 144, 37, 28),
            (-60, 113, 30, 21),
            (-74, 128, 52, 28),
            (-51, 176, 36, 27),
            (-86, 207, 53, 24),
            (-110, 97, 77, 58),
            (100, 147, 44, 31),
            (127, 147, 70, 35),
            (109, 101, 42, 34),
            (94, 190, 33, 50),
            (86, 127, 29, 29),
            (69, 102, 17, 15),
        ]:
            self.peak(*args, shift=self.rng.uniform(-11.0, 11.0), detail=1.32)
        for _ in range(64):
            x = self.rng.uniform(-320, 320)
            z = self.rng.uniform(228, 490)
            h = self.rng.uniform(32, 99) * (1 - 0.7 * np.exp(-(((x / z + 0.19) / 0.19) ** 2)))
            self.peak(
                x, z, h, self.rng.uniform(20, 59), detail=0.66, shift=self.rng.uniform(-16.0, 21.0)
            )
        for _ in range(98):
            z = self.rng.uniform(16, 179)
            x = (1 if self.rng.random() < 0.54 else -1) * (
                18 + z * 0.14 + self.rng.uniform(-6.0, 12.0)
            )
            if x > 0 and z < 124:
                x += 16
            self.peak(x, z, self.rng.uniform(1, 8), self.rng.uniform(1, 6), detail=0.32, base=-1.0)

    def tower(self, x, z, y, height, radius, *, hero=False, petals=5):
        """Blue glass between ceramic fins; a flared base, observation ledges and split crown."""
        rng = self.rng
        h, r = height, radius
        phase = rng.uniform(0.0, tau)
        shape = [
            (0.0, 1.4),
            (0.05, 1.22),
            (0.13, 0.89),
            (0.23, 0.69),
            (0.45, 0.64),
            (0.68, 0.59),
            (0.81, 0.48),
            (0.91, 0.26),
            (1.0, 0.04),
        ]
        self.lathe(
            x, z, [(y + t * h, rad * r) for t, rad in shape], GLASS, 32 if hero else 14, 0.87
        )
        # Recessed facade panels on the core keep many levels visible in wide shots.
        for t, halfwidth, level in [
            (0.06, 1.31, 0.026),
            (0.13, 1.1, 0.018),
            (0.16, 1.03, 0.011),
            (0.70, 0.614, 0.01),
        ]:
            if not hero and t in (0.16, 0.7):
                continue
            self.lathe(
                x,
                z,
                [
                    (y + (t - level) * h, r * halfwidth * 0.74),
                    (y + t * h, r * halfwidth),
                    (y + (t + 0.006) * h, r * halfwidth),
                    (y + (t + 0.01) * h, r * 0.46),
                ],
                PEARL,
                24 if hero else 12,
                0.53,
            )
            self.lathe(
                x,
                z,
                [(y + t * h, r * halfwidth * 1.005), (y + (t + 0.0024) * h, r * halfwidth * 1.005)],
                LIGHT,
                24 if hero else 12,
                0.31,
            )
        # Long bowed blades. The fin tips intentionally reach different heights.
        for i in range(petals):
            theta = tau * i / petals + phase
            tip = rng.uniform(0.72, 1.12) if i else 1.11
            t = np.array([0.0, 0.045, 0.12, 0.163, 0.195, 0.26, 0.39, 0.59, 0.73, 0.84, 0.93, 1.0])[
                :, None
            ]
            width = np.array(
                [0.59, 0.48, 0.41, 0.37, 0.31, 0.26, 0.23, 0.22, 0.21, 0.18, 0.11, 0.008]
            )[:, None]
            extent = np.array(
                [1.66, 1.29, 1.11, 0.98, 0.85, 0.77, 0.71, 0.64, 0.59, 0.56, 0.52, 0.52]
            )[:, None]
            a = theta + 0.38 * (1.0 - t) ** 4
            profile = np.array([-0.12, 0.04, 0.3, 0.04, -0.12, -0.12])
            across = np.array([-1.0, -0.92, 0.0, 0.92, 1.0, -1.0])
            u = extent + width * profile * 2.7
            v = width * across * (0.75 if hero else 1.0)
            points = xyz(
                x + r * (u * np.cos(a) - v * np.sin(a)),
                y + t * h * tip,
                z + r * (u * np.sin(a) + v * np.cos(a)),
            )
            self.grid(points, PEARL if i % 4 != 3 else GOLD, 0.94, faceted=True)
            if hero or i % 3 == 0:
                self.tube(
                    points[:, 2],
                    r * (0.012 if hero else 0.023),
                    LIGHT,
                    0.32,
                    4,
                    axis=(0.0, 0.0, 1.0),
                )
            if hero:
                self.tube(points[:, 1], r * 0.016, GOLD, 0.42, 5, axis=(0.0, 0.0, 1.0))
                self.tube(points[:, 3], r * 0.016, DARK, 0.5, 5, axis=(0.0, 0.0, 1.0))
        if hero:
            for j in range(3):
                w = [0.19, 0.13, 0.065][j]
                self.lathe(
                    x,
                    z,
                    [
                        (y + 0.88 * h, w * r),
                        (y + (1.035 + j * 0.044) * h, w * r * 0.7),
                        (y + (1.05 + j * 0.044) * h, w * r * 0.12),
                    ],
                    PEARL if j < 2 else GOLD,
                    12,
                    0.73,
                )

    def gateway(self, x, z, height, radius, yaw):
        """Vertical orbital transit hub, nested open rings with luminous undercuts."""
        axis = np.array([cos(yaw), 0.0, sin(yaw)])
        front = np.array([sin(yaw), 0.0, -cos(yaw)])
        centre = np.array([x, height, z])

        def course(theta, profile, mat, wire=0.7):
            a = theta[:, None, None]
            rad, off = np.asarray(profile).T[:, None, :, None]
            path = centre + radius * (
                (np.cos(a) * axis + np.sin(a) * np.array([0, 1, 0])) * rad + front * off
            )
            self.grid(path, mat, wire, faceted=True)

        a = np.linspace(-pi / 2, 1.5 * pi, 113)
        course(
            a,
            [
                (0.77, 0.06),
                (0.79, 0.12),
                (0.85, 0.14),
                (0.95, 0.11),
                (1.02, 0),
                (1.0, -0.1),
                (0.81, -0.14),
                (0.77, -0.08),
                (0.77, 0.06),
            ],
            PEARL,
        )
        course(a, [(0.91, 0.132), (0.98, 0.11), (1.01, 0.058)], GOLD, 0.48)
        course(a, [(0.77, 0.082), (0.76, 0.032), (0.76, -0.063), (0.78, -0.13)], GLASS, 0.37)
        for offset in (-0.06, 0.052):
            course(a, [(0.751, offset), (0.751, offset + 0.014)], LIGHT, 0.32)
        for i in range(20):
            angle = i * pi / 10
            a = np.linspace(angle + 0.014, angle + 0.285, 9)
            course(a, [(0.83, 0.141), (0.859, 0.15), (0.916, 0.137)], DARK, 0.39)
            course(a, [(0.858, 0.153), (0.865, 0.152)], LIGHT, 0.2)
            course(
                np.linspace(angle - 0.019, angle + 0.019, 3),
                [(0.773, 0.111), (0.85, 0.164), (0.94, 0.15), (1.056, 0.032), (1.0, -0.1)],
                PEARL,
                0.9,
            )
        for side in (-1, 1):
            bx, _, bz = centre + side * axis * radius * 0.93
            self.lathe(
                bx,
                bz,
                [
                    (-1.0, radius * 0.36),
                    (height - radius * 1.34, radius * 0.26),
                    (height - radius * 1.24, radius * 0.193),
                ],
                DARK,
                16,
                0.47,
            )
            self.tower(bx, bz, height - radius * 1.28, radius * 1.65, radius * 0.14, petals=4)
        for frac, length in [(-0.39, 0.43), (-0.16, 0.65), (0.0, 1.06), (0.19, 0.62), (0.4, 0.42)]:
            bx, by, bz = centre + axis * frac * radius
            self.tower(
                bx,
                bz,
                by + radius * (0.86 - frac**2 * 0.65),
                length * radius,
                0.105 * radius,
                petals=4,
            )

    def bridge(self, start, end, height, width, arches, bow, *, train=False):
        a, b = np.array(start), np.array(end)
        side = unit(np.array([(b - a)[1], -(b - a)[0]]))
        span = np.linalg.norm(b - a) / arches

        def path(t, y, d):
            centre, _ = track(a, b, bow, t)
            return xyz(centre[..., 0] + side[0] * d, y, centre[..., 1] + side[1] * d)

        # Each span is one continuous hollow vault, drawn from the two pier feet.
        angle = np.linspace(-pi / 2, pi / 2, 23)
        chord = (1.0 + 0.857 * np.sin(angle)) * 0.5
        h = height - 0.72 - width * 0.21
        arch = h - span * 0.43 * (1.0 - np.cos(angle))
        t = (np.arange(arches)[:, None, None] + chord[None, :, None]) / arches
        for sign in (-1.0, 1.0):
            self.grid(
                path(
                    t,
                    np.stack([arch, arch + 0.16 * width, np.full_like(arch, height - 0.3)]).T,
                    sign * width * np.array([0.42, 0.51, 0.51]),
                ),
                PEARL,
                1.0,
            )
            if train:
                # A continuous moulding follows the vault just outside the keystone.
                rib = np.minimum(height - 0.33, arch + 0.89)[:, None]
                self.grid(
                    path(
                        t,
                        rib + np.array([-0.26, -0.033, 0.0]),
                        sign * width * np.array([0.512, 0.546, 0.518]),
                    ),
                    DARK,
                    0.63,
                )
            for dh, off, r, material in [(0.14, 0.537, 0.024, GOLD), (0.038, 0.49, 0.024, LIGHT)]:
                self.tube(
                    path(t[..., 0], arch + width * dh, sign * width * off),
                    width * r,
                    material,
                    0.45,
                    5,
                    axis=(side[0], 0.0, side[1]),
                )
        self.grid(path(t, arch[:, None], width * np.array([-0.42, 0.42])), DARK, 0.8)
        for i in range(arches + 1):
            x, _, z = path(np.array(i / arches), 0.0, 0.0)
            foot = h - span * 0.426
            r = span * 0.073
            self.lathe(
                x,
                z,
                [
                    (-2.0, r * 1.96),
                    (0.6, r * 1.38),
                    (0.96, r * 1.07),
                    (foot * 0.69, r * 0.9),
                    (foot * 0.93, r),
                    (foot + 0.43, r * 1.14),
                    (height - 0.28, r * 1.04),
                ],
                PEARL,
                10,
                0.88,
                oval=width * 0.53 / r,
            )
            self.lathe(
                x,
                z,
                [(foot - 0.18, r * 1.16), (foot + 0.09, r * 1.16)],
                GOLD,
                12,
                0.66,
                oval=width * 0.52 / r,
            )
            self.lathe(
                x, z, [(0.72, r * 1.49), (0.86, r * 1.46)], LIGHT, 12, 0.4, oval=width * 0.53 / r
            )
            if train:
                for offset in (-1.0, 1.0):
                    flank = side * width * 0.5 * offset
                    self.lathe(
                        x + flank[0],
                        z + flank[1],
                        [
                            (-1.0, 0.51),
                            (0.77, 0.44),
                            (1.6, 0.27),
                            (foot * 0.86, 0.235),
                            (foot + 0.6, 0.32),
                            (height - 0.6, 0.13),
                            (height + 1.57, 0.026),
                        ],
                        DARK,
                        8,
                        0.64,
                    )
                    self.lathe(
                        x + flank[0],
                        z + flank[1],
                        [
                            (foot + 0.45, 0.338),
                            (foot + 0.76, 0.301),
                            (height - 0.46, 0.18),
                            (height - 0.38, 0.003),
                        ],
                        GOLD,
                        8,
                        0.41,
                    )
                    self.lathe(
                        x + flank[0], z + flank[1], [(1.2, 0.36), (1.37, 0.32)], LIGHT, 8, 0.29
                    )
        t = np.linspace(0, 1, arches * 10 + 1)[:, None]
        for mat, outline in [
            (
                PEARL,
                [
                    (-0.54, 0.15),
                    (-0.565, -0.29),
                    (-0.42, -0.58),
                    (0.42, -0.58),
                    (0.565, -0.29),
                    (0.54, 0.15),
                ],
            ),
            (DARK, [(-0.54, 0.15), (0.54, 0.15)]),
            (GOLD, [(0.545, 0.15), (0.545, 0.34), (0.51, 0.42), (0.49, 0.15)]),
            (RAIL if train else LIGHT, [(0.554, 0.05), (0.557, 0.18), (0.556, 0.26)]),
            (LIGHT, [(-0.548, 0.04), (-0.545, 0.15)]),
        ]:
            lateral, dy = np.array(outline).T
            self.grid(
                path(t, height + dy, width * lateral), mat, 0.67, seed=0.46 if mat == RAIL else None
            )
        if train:
            # The train is modelled in local coordinates. Its vertices follow the
            # track in the vertex shader, including the taper of the lead car.
            w, v = np.meshgrid(np.linspace(0, tau, 22), np.linspace(0.0, 1.0, 118))
            cap = np.minimum(np.clip(v / 0.129, 0.0, 1.0), np.clip((1.0 - v) / 0.093, 0.0, 1.0))
            radius = np.sqrt(np.clip(1.0 - (cap - 1.0) ** 2, 0.0, 1.0))
            joints = 1.0 - 0.076 * np.exp(-(((np.mod(v * 4.0 + 0.5, 1.0) - 0.5) * 34.0) ** 2))
            y = height + 0.86 + 0.65 * np.sin(w) * radius * joints - 0.19 * (1.0 - cap)
            self.grid(
                xyz(width * 0.3 * np.cos(w) * radius * joints, y, v * span * arches * 0.147),
                TRAIN,
                0.36,
                seed=0.95,
                seam=True,
            )

    def build(self):
        self.terrain()
        self.bridge((-72, 218), (40, 198), 14, 2.0, 12, -6.0)
        self.bridge((-49, 258), (86, 263), 26, 1.9, 14, 2.0)
        self.bridge(*VIADUCT, train=True)
        self.bridge((21, 154), (84.0, 112.0), 20.0, 2.2, 7, -4.0)
        self.gateway(54.0, 104.0, 29.0, 14.3, 0.32)
        self.gateway(52.0, 149.0, 24.0, 9.0, 0.13)
        self.shelf(22, 158, 24, 12, 17, trees=134, size=2.0)
        self.shelf(4, 171, 8, 7.4, 8)
        self.shelf(-42, 217, 14, 9, 13)
        self.shelf(12, 147, 10, 9, 10, trees=38, size=1.6)
        self.shelf(27, 128, 8, 7.5, 6, trees=39, size=1.4)
        self.shelf(45, 99, 10, 14, 9, trees=42, size=1.9)
        self.shelf(63, 109, 14, 12, 12, trees=61, size=2.2)
        self.shelf(-34, 103, 10, 6, 9, trees=61, size=1.8)
        self.shelf(-35, 153, 13, 12, 17, trees=50, size=2.0)
        self.tower(22, 155, 8, 52, 7.1, hero=True, petals=8)
        self.tower(11, 158, 7, 33, 3.8, hero=True)
        self.tower(34, 161, 9, 39, 4.2, hero=True)
        self.tower(-33, 153, 8, 31, 3.4, hero=True)
        self.tower(-38, 161, 6, 21, 2.1)
        self.tower(3.0, 179, 1.5, 34.0, 3.1)
        self.tower(4.0, 170.0, 5.0, 15.0, 2.65)
        # Smaller spires and terraced blocks at the water's edge establish scale.
        urban_rng = np.random.default_rng(42)
        for cx, cz, h, spread in [
            (16.0, 146.0, 8.0, 8.0),
            (37.0, 155.0, 8.5, 7.0),
            (-31.0, 150.0, 8.8, 6.0),
            (7.0, 174.0, 5.0, 5.0),
        ]:
            for _ in range(13):
                angle = urban_rng.uniform(0.0, tau)
                rad = spread * urban_rng.uniform(0.46, 1.0)
                x = cx + rad * np.cos(angle)
                z = cz + rad * np.sin(angle)
                w = urban_rng.uniform(0.47, 1.53)
                y = h + urban_rng.uniform(3.0, 11.0)
                self.lathe(
                    x,
                    z,
                    [(-0.07, w * 1.23), (y - 1.42, w * 0.93), (y - 0.5, w * 0.8), (y, w * 0.51)],
                    GLASS,
                    10,
                    0.63,
                )
                self.lathe(x, z, [(y - 0.7, w * 0.83), (y - 0.56, w * 0.84)], LIGHT, 10, 0.34)
                self.lathe(
                    x,
                    z,
                    [(y - 0.52, w * 0.86), (y + 0.21, w * 0.48), (y + 0.6, 0.025)],
                    PEARL,
                    10,
                    0.58,
                )
        self.tower(85, 139, 15, 28.0, 3.0)
        for _ in range(74):
            x = self.rng.uniform(-7.0, 95.0)
            z = self.rng.uniform(167.0, 267.0)
            h = self.rng.uniform(8.0, 48.0) * (0.75 + 0.32 * np.cos(x * 0.17))
            self.tower(x, z, -0.9, h, self.rng.uniform(0.9, 3.6), petals=4)
        for i in range(3):
            x, y, z, r = [(-43, 36, 117, 10.8), (-60, 40, 142, 3.3), (-28, 29, 115, 2.2)][i]
            self.shelf(
                x,
                z,
                r,
                r * 1.26,
                r * 0.8,
                bottom=y,
                float_rock=True,
                trees=54 if i == 0 else 8,
                size=r * 0.17,
            )
            if i == 0:
                self.peak(x - 2.0, z, 6.3, 6.0, base=y + r * 1.21, shift=-1.5, detail=0.65)
                self.tower(x + 2.0, z, y + r * 1.22, 7.0, 0.94)
                self.tower(x + 4.0, z, y + r * 1.2, 4.2, 0.43)
                for _ in range(26):
                    self.shelf(
                        x + self.rng.uniform(-14, 14),
                        z + self.rng.uniform(-5.0, 5.0),
                        self.rng.uniform(0.2, 1.4),
                        self.rng.uniform(0.4, 2.1),
                        1.0,
                        bottom=y + self.rng.uniform(-0.6, 10),
                        float_rock=True,
                    )
        self.pines()
        for x, y, z, w in (*CASCADES, *SPRAYS):
            u, t = np.meshgrid(np.linspace(-0.5, 0.5, 10), np.linspace(0.0, 1.0, 44))
            self.grid(
                xyz(
                    x + u * w * (1.0 + t * 2.15) + np.sin(t * 7) * 0.18,
                    y - 1.03 * t * t * y,
                    z - t * w * 4.06 + 0.23 * np.sin(u * 19),
                ),
                FALL,
                0.32,
            )
        result = np.concatenate(self.parts)
        self.parts.clear()
        if not np.all(np.isfinite(result)):
            raise ValueError("Non-finite geometry in the city")
        return result
