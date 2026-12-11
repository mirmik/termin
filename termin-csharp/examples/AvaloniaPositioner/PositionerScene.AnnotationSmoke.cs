using System;
using System.Numerics;

namespace AvaloniaPositioner;

internal sealed partial class PositionerScene
{
    internal unsafe void VerifyAnnotations(int width, int height)
    {
        int stride = checked(width * 4);
        var pixels = new byte[checked(stride * height)];
        var savedScale = _annotationScale;
        var savedCameraPosition = _camera.Position;
        var savedCameraRotation = _camera.Rotation;
        var savedAzimuth = _turntable.Rotation;
        var savedLift = _carriage.Position;
        try
        {
            var one = VerifyDensity(1);
            var two = VerifyDensity(2);
            CheckNear(two.Width, 2 * one.Width, 3, "P1 ink width at 2× density");
            CheckNear(two.Height, 2 * one.Height, 3, "P1 ink height at 2× density");
            Console.WriteLine("AVALONIA_POSITIONER_ANNOTATIONS_OK 12 DIP, offset (8,-17), density 1x and 2x");
        }
        finally
        {
            _camera.Position = savedCameraPosition;
            _camera.Rotation = savedCameraRotation;
            _turntable.Rotation = savedAzimuth;
            _carriage.Position = savedLift;
            _p1OffsetDip = LabelOffsetDip;
            SetAnnotationScale(savedScale);
        }

        InkBounds VerifyDensity(float density)
        {
            SetAnnotationScale(density);
            SetPose(0, 0);
            SetCamera(-45, 27, 5.8);
            Capture(Vector2.Zero);
            var atAnchor = FindInk((r, g, b) => g > 120 && g > r + 50 && g > b + 50, "P1");
            Capture(LabelOffsetDip);
            var initial = ReadMarker();
            CheckNear(initial.Text.Left - atAnchor.Left, 8 * density, 1, "P1 horizontal offset");
            CheckNear(initial.Text.Bottom - atAnchor.Bottom, -17 * density, 1, "P1 vertical offset");

            var reference = FindInk((r, g, b) => r > 140 && g < r / 3 && b < r / 3, "REF");
            var source = FindInk((r, g, b) => r > 175 && Math.Abs(g - r) < 8 && Math.Abs(b - r) < 8, "Источник");
            if (reference.Width <= initial.Text.Width || source.Width < 2 * reference.Width)
                throw new InvalidOperationException("The REF or Источник glyph run is missing or incomplete.");

            SetPose(65, 0.65);
            SetCamera(-22, 33, 5.8);
            Capture(LabelOffsetDip);
            var moved = ReadMarker();
            if (Vector2.Distance(moved.Center, initial.Center) < 15)
                throw new InvalidOperationException("Moving the probe and orbiting the camera did not move the marker.");
            CheckTracking(initial, moved);

            SetCamera(-22, 33, 8.3);
            Capture(LabelOffsetDip);
            var zoomed = ReadMarker();
            if (Vector2.Distance(moved.Center, zoomed.Center) < 6)
                throw new InvalidOperationException("Zooming the camera did not move the test marker on screen.");
            CheckTracking(moved, zoomed);
            return initial.Text;
        }

        void Capture(Vector2 offset)
        {
            _p1OffsetDip = offset;
            fixed (byte* buffer = pixels)
                Render((IntPtr)buffer, stride, (nuint)pixels.Length);
        }

        (Vector2 Center, InkBounds Text) ReadMarker()
        {
            var ring = FindInk((r, g, b) => r > 100 && b > 100 && g < Math.Min(r, b) - 60, "P1 ring");
            var text = FindInk((r, g, b) => g > 120 && g > r + 50 && g > b + 50, "P1");
            return (new Vector2((ring.Left + ring.Right) * 0.5f, (ring.Top + ring.Bottom) * 0.5f), text);
        }

        InkBounds FindInk(Func<int, int, int, bool> matches, string name)
        {
            int left = width, top = height, right = -1, bottom = -1, count = 0;
            for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x)
            {
                int i = y * stride + x * 4;
                if (!matches(pixels[i + 2], pixels[i + 1], pixels[i]))
                    continue;
                left = Math.Min(left, x);
                top = Math.Min(top, y);
                right = Math.Max(right, x);
                bottom = Math.Max(bottom, y);
                ++count;
            }
            if (count < 8)
                throw new InvalidOperationException($"Expected visible {name} pixels, found {count}.");
            return new InkBounds(left, top, right, bottom);
        }

        static void CheckTracking((Vector2 Center, InkBounds Text) before, (Vector2 Center, InkBounds Text) after)
        {
            CheckNear(after.Text.Left - after.Center.X, before.Text.Left - before.Center.X, 2, "P1 follows ring in X");
            CheckNear(after.Text.Bottom - after.Center.Y, before.Text.Bottom - before.Center.Y, 2, "P1 follows ring in Y");
            CheckNear(after.Text.Width, before.Text.Width, 1, "P1 ink width after camera change");
            CheckNear(after.Text.Height, before.Text.Height, 1, "P1 ink height after camera change");
        }

        static void CheckNear(float actual, float expected, float tolerance, string caption)
        {
            if (Math.Abs(actual - expected) > tolerance)
                throw new InvalidOperationException($"{caption}: expected {expected}, got {actual}.");
        }
    }

    private readonly record struct InkBounds(int Left, int Top, int Right, int Bottom)
    {
        public int Width => Right - Left + 1;
        public int Height => Bottom - Top + 1;
    }
}
