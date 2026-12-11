using System;
using System.Numerics;
using Termin.Native;

namespace AvaloniaPositioner;

internal sealed partial class PositionerScene
{
    internal void VerifyPlacement(System.Action render, Func<string, ulong> frameHash, double aspect)
    {
        var oldAz = _turntable.Rotation;
        var oldLift = _carriage.Position;
        var oldRoll = _roll.Rotation;
        var oldCarriage = CarriageWorldPosition;
        ulong withoutGizmo = frameHash("placement-before");

        SelectPlacementTarget(1);
        render();
        Check(frameHash("placement-floor") != withoutGizmo, "The selected base gizmo produced no visible pixels.");
        using var view = _cameraComponent!.get_view_matrix();
        using var projection = _cameraComponent.compute_projection_matrix(aspect);

        var oldBase = _basePose;
        var translation = new Vector3(0.35f, 0.22f, 0);
        float extent = ArrowLength(oldBase.Position);
        var planeHandle = oldBase.Position + new Vector3(0.35f * extent, 0.35f * extent, 0);
        Check(BeginPlacement(Project(planeHandle)), "The floor XY handle did not capture the pointer.");
        MovePlacementPointer(Project(planeHandle + translation));
        Check(_basePose.Position == oldBase.Position, "The preview was written to the document prematurely.");
        Check(Vector3.Distance(_base.Position, oldBase.Position + translation) < 0.005f, "The XY preview is incorrect.");
        EndPlacement(Project(planeHandle + translation));
        render();
        Check(Vector3.Distance(_basePose.Position, oldBase.Position + translation) < 0.005f &&
              _basePose.Position.Z == oldBase.Position.Z, "The XY edit did not commit at the original height.");
        Check(Vector3.Distance(CarriageWorldPosition, oldCarriage + translation) < 0.005f,
            "The carriage did not inherit the base translation.");

        var beforeTurn = _basePose;
        var pivot = beforeTurn.Position + new Vector3(0.12f, -0.08f, 0.2f);
        _gizmo!.SetTarget(beforeTurn, TransformGizmoMode.Floor, pivot);
        render();
        var ring = Vector3.Normalize(new Vector3(-1, -1, 0)) * (0.75f * ArrowLength(pivot));
        var yaw = Quaternion.CreateFromAxisAngle(Vector3.UnitZ, Radians(45));
        Check(BeginPlacement(Project(pivot + ring)), "The floor Z ring did not capture the pointer.");
        EndPlacement(Project(pivot + Vector3.Transform(ring, yaw)));
        render();
        var expectedBase = pivot + Vector3.Transform(beforeTurn.Position - pivot, yaw);
        var expectedCarriage = pivot + Vector3.Transform(oldCarriage + translation - pivot, yaw);
        Check(Vector3.Distance(_basePose.Position, expectedBase) < 0.005f &&
              Quaternion.Dot(_basePose.Rotation, yaw) > 0.999f, "The base did not rotate around the supplied pivot.");
        Check(Vector3.Distance(CarriageWorldPosition, expectedCarriage) < 0.005f &&
              _turntable.Rotation == oldAz && _carriage.Position == oldLift && _roll.Rotation == oldRoll,
            "Moving the base changed a drive coordinate or failed to move the carriage.");

        SelectPlacementTarget(2);
        render();
        var beforeLift = _probePose;
        var zHandle = beforeLift.Position + 0.9f * ArrowLength(beforeLift.Position) * Vector3.UnitZ;
        var lifted = zHandle + 0.27f * Vector3.UnitZ;
        Check(BeginPlacement(Project(zHandle)), "The probe Z handle did not capture the pointer.");
        MovePlacementPointer(Project(lifted));
        Check(Math.Abs(_probe.Position.Z - beforeLift.Position.Z - 0.27f) < 0.005f,
            "The probe did not preview the vertical change.");
        CancelPlacement();
        Check(_probe.Position == beforeLift.Position && _probePose.Position == beforeLift.Position && !IsPlacing,
            "Cancelling changed the document or left the preview pose applied.");
        Check(BeginPlacement(Project(zHandle)), "The probe handle failed to capture after cancellation.");
        EndPlacement(Project(lifted));
        Check(Vector3.Distance(_probePose.Position, beforeLift.Position + 0.27f * Vector3.UnitZ) < 0.005f,
            "The probe height edit did not commit.");

        SelectPlacementTarget(0);
        Console.WriteLine("AVALONIA_POSITIONER_GIZMO_OK");

        Vector2 Project(Vector3 point)
        {
            using var world = new Vec3(point.X, point.Y, point.Z);
            using var camera = view.transform_point(world);
            using var ndc = projection.transform_point(camera);
            return new Vector2((float)(0.5 + ndc.x / 2), (float)(0.5 + ndc.y / 2));
        }

        float ArrowLength(Vector3 point)
        {
            using var world = new Vec3(point.X, point.Y, point.Z);
            using var camera = view.transform_point(world);
            using var vertical = Vec3.unit_z();
            using var projectedVertical = projection.transform_direction(vertical);
            return (float)(0.3 * camera.y / Math.Abs(projectedVertical.y));
        }

        static void Check(bool success, string message)
        {
            if (!success)
                throw new InvalidOperationException(message);
        }
    }
}
