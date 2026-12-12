using System;
using System.Numerics;
using Termin.Native;

namespace AvaloniaPositioner;

internal sealed partial class PositionerScene
{
    internal void Readout(string stage, int width, int height)
    {
        using var view = _cameraComponent!.get_view_matrix();
        using var projection = _cameraComponent.compute_projection_matrix((double)width / height);

        void Report(string name, Vector3 point)
        {
            using var world = new Vec3(point.X, point.Y, point.Z);
            using var camera = view.transform_point(world);
            using var ndc = projection.transform_point(camera);
            // Pixel indices start at zero. The first pixel centre is at 0.5, 0.5.
            var x = (0.5 + 0.5 * ndc.x) * width - 0.5;
            var y = (0.5 + 0.5 * ndc.y) * height - 0.5;
            Console.WriteLine(FormattableString.Invariant(
                $"READOUT {stage} {name} {point.X:R} {point.Y:R} {point.Z:R} {x:R} {y:R}"));
        }

        Report("carriage", CarriageWorldPosition);
        Report("p1", Vector3.Transform(new Vector3(0.42f, 0, 0), _roll.WorldMatrix));
    }
}
