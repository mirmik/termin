# /// script
# requires-python = ">=3.10,<3.14"
# dependencies = ["numpy==2.2.6", "moderngl==5.12.0", "glcontext==3.0.0"]
# ///
"""Render a procedural fly-through with two world-space construction waves."""

import argparse
from contextlib import contextmanager
import math
from pathlib import Path
import subprocess
import time

import moderngl as gl
import numpy as np

from score import write_score
from world import CASCADES, Model, VIADUCT, headlight

HERE = Path(__file__).resolve().parent
DEFAULT_OUTPUT = HERE.parents[2] / "build" / "branding" / "city"
DURATION = 15


def camera(t):
    """An uninterrupted crane and dolly, with a slow ease out over the bay."""
    u = t / DURATION
    settle = max(0.0, (u - 0.75) * 4.0)
    ease = u * (1.32 - u * 0.32) + 0.17 * settle * settle * (1.0 - settle)
    lift = u * u * (3 - 2 * u)
    position = (-5.8 + 9.1 * ease, 1.64 + 4.93 * lift, -52.0 + 55.0 * ease)
    yaw = 0.049 - 0.045 * ease
    pitch = -0.042 + 0.166 * (1 - math.exp(-t * 0.46)) + 0.005 * lift
    right = (math.cos(yaw), 0.0, -math.sin(yaw))
    forward = (math.sin(yaw) * math.cos(pitch), math.sin(pitch), math.cos(yaw) * math.cos(pitch))
    up = np.cross(forward, right)
    basis = np.array([right, up, forward], dtype="f4")
    return position, basis, 0.762 - 0.063 * ease


def target(ctx, shape, dtype="f2", depth=False):
    texture = ctx.texture(shape, 4, dtype=dtype)
    texture.repeat_x = texture.repeat_y = False
    return ctx.framebuffer([texture], ctx.depth_renderbuffer(shape) if depth else None)


class Shot:
    def __init__(self, width, height, gpu):
        self.size = width, height
        self.ctx = ctx = gl.create_standalone_context(backend="egl", require=430, device_index=gpu)
        print(f"Renderer: {ctx.info['GL_RENDERER']}, {width}×{height}", flush=True)
        self.common = "#version 430\n" + (HERE / "frame.glsl").read_text()
        self.world = self.program("world.vert", "world.frag")
        self.sparks = self.program("sparks.vert", "sparks.frag")
        self.depth = self.program("depth.vert", None)
        self.background = self.program("screen.vert", "sky.frag")
        self.clouds = self.program("screen.vert", "clouds.frag")
        self.lake = self.program("screen.vert", "lake.frag")
        self.scatter = self.program("screen.vert", "scatter.frag")
        self.finish = self.program("screen.vert", "finish.frag")
        self.display = self.program("screen.vert", "display.frag")
        for prog in (self.world, self.lake):
            prog["trackStart"] = VIADUCT[0]
            prog["trackEnd"] = VIADUCT[1]
            prog["bow"] = VIADUCT[5]
        for prog in (self.world, self.scatter):
            prog["falls"].write(np.asarray(CASCADES, dtype="f4"))
        self.lake["spanCount"] = VIADUCT[4]
        self.passes = {
            prog: ctx.vertex_array(prog, [])
            for prog in (
                self.background,
                self.clouds,
                self.lake,
                self.scatter,
                self.finish,
                self.display,
            )
        }
        model = Model().build()
        print(f"{len(model) // 3:,} triangles", flush=True)
        geometry = ctx.buffer(model)
        self.mesh = ctx.vertex_array(
            self.world,
            [
                (
                    geometry,
                    "3f 3f 2f 1f 1f 1f",
                    "vertex",
                    "normal",
                    "coord",
                    "material",
                    "seed",
                    "edgeWeight",
                )
            ],
        )
        # Use actual mesh vertices as anchors. Avoid drawing every branch of a
        # nearby fir as a separate ray of light.
        rng = np.random.default_rng(4137)
        sample = model[rng.integers(0, len(model), size=72000)]
        anchors = sample[(sample[:, 8] < 6) & (sample[:, 1] > 1.6) & (sample[:, 2] < 248.0)]
        flares = np.column_stack((anchors[:6800, :3], rng.random(len(anchors[:6800])))).astype("f4")
        self.spark_count = len(flares)
        self.rays = ctx.vertex_array(
            self.sparks, [(ctx.buffer(flares), "3f 1f /i", "origin", "randomValue")]
        )
        self.occluders = ctx.vertex_array(
            self.depth, [(geometry, "3f 20x 1f 8x", "vertex", "material")]
        )
        data = np.random.default_rng(4332).integers(0, 256, (96, 96, 96), dtype=np.uint8)
        self.noise = ctx.texture3d(data.shape, 1, data, dtype="f1")
        self.noise.filter = (gl.LINEAR, gl.LINEAR)
        self.noise.use(0)
        self.dome = target(
            ctx, (min(5376, max(2048, int(width * 1.98))), min(3336, max(1280, int(height * 2.35))))
        )
        self.dome.use()
        self.passes[self.clouds].render(vertices=3)
        self.dome.color_attachments[0].use(1)
        shadow = ctx.depth_texture((6144, 4096))
        shadow.repeat_x = shadow.repeat_y = False
        shadow.compare_func = "<="
        shadow.filter = gl.LINEAR, gl.LINEAR
        self.sun_view = ctx.framebuffer(depth_attachment=shadow)
        self.sun_view.use()
        self.sun_view.clear(depth=1.0)
        ctx.enable(gl.DEPTH_TEST)
        self.occluders.render()
        shadow.use(2)
        self.mirror = target(ctx, self.size, depth=True)
        depth = ctx.depth_texture(self.size)
        depth.compare_func = ""
        depth.filter = gl.NEAREST, gl.NEAREST
        depth.use(5)
        self.scene = ctx.framebuffer([ctx.texture(self.size, 4, dtype="f2")], depth)
        self.scene.color_attachments[0].repeat_x = False
        self.scene.color_attachments[0].repeat_y = False
        self.haze = target(ctx, (width // 3, height // 3))
        self.haze.color_attachments[0].use(6)
        self.exposure = target(ctx, self.size)
        self.exposure.color_attachments[0].use(7)
        self.result = target(ctx, self.size, dtype="f1")
        ctx.finish()

    def program(self, vertex, fragment):
        def read(name):
            return self.common + "\n#line 1\n" + (HERE / name).read_text()

        program = self.ctx.program(
            vertex_shader=read(vertex),
            fragment_shader=read(fragment) if fragment else "#version 430\nvoid main(){}",
        )
        for i, name in enumerate(
            (
                "noiseVolume",
                "clouds",
                "shadows",
                "mirrorView",
                "picture",
                "sceneDepth",
                "haze",
                "exposure",
            )
        ):
            if name in program:
                program[name] = i
        if "size" in program:
            program["size"] = self.size
        return program

    def subframe(self, t, offset, weight):
        position, basis, lens = camera(t)
        train_progress = 0.169 * (t - 8.91)
        self.world["trainProgress"] = train_progress
        ctx = self.ctx
        for program in (
            self.background,
            self.world,
            self.lake,
            self.sparks,
            self.scatter,
            self.finish,
        ):
            for name, value in (
                ("time", t),
                ("basis", tuple(basis.flat)),
                ("lens", lens),
                ("jitter", offset),
            ):
                if name in program:
                    program[name] = value

        for flip, view in [(-1.0, self.mirror), (1.0, self.scene)]:
            view.use()
            view.clear(depth=1.0)
            for program in (
                self.background,
                self.world,
                self.lake,
                self.sparks,
                self.scatter,
                self.finish,
            ):
                if "eye" in program:
                    program["eye"] = (position[0], position[1] * flip, position[2])
                program["flip"] = flip
            ctx.disable(gl.DEPTH_TEST)
            self.passes[self.background].render(vertices=3)
            ctx.enable(gl.DEPTH_TEST)
            self.mesh.render()
            if flip > 0:
                self.passes[self.lake].render(vertices=3)
            view.depth_mask = False
            ctx.enable(gl.BLEND)
            ctx.blend_func = gl.ONE, gl.ONE
            self.rays.render(vertices=12, instances=self.spark_count)
            ctx.disable(gl.BLEND)
            view.depth_mask = True
            source = view.color_attachments[0]
            source.build_mipmaps()
            source.use(3 if flip < 0 else 4)

        ctx.disable(gl.DEPTH_TEST)
        self.haze.use()
        self.passes[self.scatter].render(vertices=3)
        self.exposure.use()
        self.finish["headlight"] = headlight(train_progress)
        self.finish["weight"] = weight
        ctx.enable(gl.BLEND)
        ctx.blend_func = gl.ONE, gl.ONE
        self.passes[self.finish].render(vertices=3)
        ctx.disable(gl.BLEND)

    def frame(self, t, samples=1, fps=30):
        # Integrate linear light over a 180-degree shutter. A different
        # subpixel at each instant keeps fine wires and specular glints stable.
        self.exposure.use()
        self.exposure.clear()
        for index in range(samples):
            dt = ((index + 0.5) / samples - 0.5) * 0.5 / fps
            offset = ((index + 0.5) / samples - 0.5, ((-index) % samples + 0.5) / samples - 0.5)
            self.subframe(max(0.0, t + dt), offset, 1.0 / samples)
        self.result.use()
        self.display["time"] = t
        self.passes[self.display].render(vertices=3)
        return self.result.read(components=3, alignment=1)

    def close(self):
        self.ctx.release()


@contextmanager
def encoder(path, size, options):
    width, height = size
    command = [
        "ffmpeg",
        "-v",
        "error",
        "-nostdin",
        "-y",
        "-f",
        "rawvideo",
        "-pix_fmt",
        "rgb24",
        "-s",
        f"{width}x{height}",
        "-r",
        str(options.fps),
        "-i",
        "pipe:0",
    ]
    video = path.suffix == ".mp4"
    out_w, out_h = width // options.ss, height // options.ss
    vf = f"vflip,scale={out_w}:{out_h}:flags=lanczos"
    if video:
        if options.audio:
            command.extend(["-i", str(options.audio), "-c:a", "aac", "-b:a", "256k", "-shortest"])
        vf += ":out_color_matrix=bt709,format=yuv420p"
        command.extend(
            [
                "-c:v",
                "libx264",
                "-preset",
                "medium",
                "-crf",
                str(options.crf),
                "-colorspace",
                "bt709",
                "-color_trc",
                "bt709",
                "-color_primaries",
                "bt709",
                "-movflags",
                "+faststart",
            ]
        )
    else:
        command.extend(["-frames:v", "1", "-update", "1"])
    command.extend(["-vf", vf, str(path)])
    with subprocess.Popen(command, stdin=subprocess.PIPE) as proc:
        try:
            yield proc.stdin
        finally:
            proc.stdin.close()
        if proc.wait():
            raise subprocess.CalledProcessError(proc.returncode, command)


def parse_args():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--width", type=int, default=1920, help="16:9 output, multiple of 32")
    parser.add_argument("--ss", type=int, default=2, help="supersampling along each axis")
    parser.add_argument("--fps", type=int, default=30)
    parser.add_argument(
        "--samples",
        type=int,
        default=3,
        help="subframes per video frame, using a 180-degree shutter",
    )
    parser.add_argument("--crf", type=int, default=17)
    parser.add_argument("--gpu", type=int, default=0, help="EGL device index")
    parser.add_argument("--output", type=Path, default=DEFAULT_OUTPUT)
    sound = parser.add_mutually_exclusive_group()
    sound.add_argument("--silent", action="store_true", help="omit the original score")
    sound.add_argument(
        "--score-only", action="store_true", help="export the stereo WAV without using a GPU"
    )
    parser.add_argument(
        "--stills", nargs="+", type=float, metavar="SECOND", help="render only the given times"
    )
    options = parser.parse_args()
    if (
        options.width < 320
        or options.width % 32
        or options.fps < 1
        or options.ss < 1
        or options.samples < 1
    ):
        parser.error(
            "Use a width divisible by 32 (at least 320 px), positive fps and sampling factor"
        )
    if not 0 <= options.crf <= 51:
        parser.error("CRF must lie between 0 and 51")
    if options.score_only and options.stills:
        parser.error("--score-only and --stills are mutually exclusive")
    if options.stills and not all(0 <= t <= DURATION for t in options.stills):
        parser.error(f"Still times must lie between 0 and {DURATION}")
    return options


def main():
    options = parse_args()
    options.output.mkdir(parents=True, exist_ok=True)
    options.audio = None
    if not options.stills and not options.silent:
        options.audio = options.output / "Termin-City-Score.wav"
        print(f"Writing {options.audio}", flush=True)
        write_score(options.audio, DURATION)
        if options.score_only:
            return
    size = options.width * options.ss, options.width * 9 // 16 * options.ss
    shot = Shot(*size, options.gpu)
    start = time.monotonic()
    try:
        if options.stills:
            for t in options.stills:
                path = options.output / f"city-{t:06.3f}.png"
                with encoder(path, size, options) as stream:
                    stream.write(shot.frame(t))
                print(path, flush=True)
        else:
            count = DURATION * options.fps
            path = options.output / "Termin-City-3D.mp4"
            with encoder(path, size, options) as stream:
                for i in range(count):
                    stream.write(shot.frame(i / options.fps, options.samples, options.fps))
                    if (i + 1) % options.fps == 0:
                        print(
                            f"{i + 1}/{count} video frames after {time.monotonic() - start:.1f} s",
                            flush=True,
                        )
            print(path, flush=True)
    finally:
        shot.close()


if __name__ == "__main__":
    main()
