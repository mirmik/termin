#include <termin/physics/physics_world.hpp>

#include <algorithm>

namespace termin::physics {
    void PhysicsWorld::set_collision_world(CollisionWorld* cw) {
        if (geometry_->current == cw)
            return;
        geometry_->detach();
        geometry_->current = cw;
        if (cw)
            for (const auto& shape : geometry_->shapes)
                cw->add(shape.get());
    }
    CollisionWorld* PhysicsWorld::collision_world() const {
        return geometry_->current;
    }
    CollisionWorld* PhysicsWorld::ensure_collision_world() {
        if (!geometry_->current) {
            if (!geometry_->local)
                geometry_->local = std::make_unique<CollisionWorld>();
            set_collision_world(geometry_->local.get());
        }
        return geometry_->current;
    }
    size_t PhysicsWorld::add_body(const RigidBody& body) {
        bodies_.push_back(body);
        return bodies_.size() - 1;
    }
    void PhysicsWorld::reset_body_pose(size_t i, const Pose3& pose) {
        auto& body = bodies_.at(i);
        body.set_shape_pose(pose);
        body.linear_velocity = {};
        body.angular_velocity = {};
        body.force = {};
        body.torque = {};
        std::erase_if(contacts_, [&body](const Contact& c) { return c.body_a == &body || c.body_b == &body; });
        if (auto it = body_to_collider_.find(i); it != body_to_collider_.end()) {
            Collider* collider = it->second;
            collider->linear_velocity = {};
            collider->angular_velocity = {};
            sync_collider_pose(body, collider);
        }
    }
    void PhysicsWorld::register_collider(size_t i, Collider* c) {
        if (i >= bodies_.size() || !c)
            return;
        unregister_collider(i);
        collider_to_body_[c] = i;
        body_to_collider_[i] = c;
    }
    void PhysicsWorld::unregister_collider(size_t i) {
        auto it = body_to_collider_.find(i);
        if (it == body_to_collider_.end())
            return;
        collider_to_body_.erase(it->second);
        body_to_collider_.erase(it);
    }
    void PhysicsWorld::clear() {
        bodies_.clear();
        geometry_->detach();
        geometry_->shapes.clear();
        collider_to_body_.clear();
        body_to_collider_.clear();
        contacts_.clear();
    }
    size_t PhysicsWorld::add_box(const Vec3& size, double mass, const Pose3& p, bool stat) {
        size_t i = add_body(RigidBody::create_box(size, mass, p, stat));
        auto c = std::make_shared<BoxCollider>(size * 0.5, GeneralPose3(p.ang, p.lin));
        auto* world = ensure_collision_world();
        geometry_->shapes.push_back(c);
        world->add(c.get());
        register_collider(i, c.get());
        return i;
    }
    size_t PhysicsWorld::add_sphere(double r, double mass, const Pose3& p, bool stat) {
        size_t i = add_body(RigidBody::create_sphere(r, mass, p, stat));
        auto c = std::make_shared<SphereCollider>(r, GeneralPose3(p.ang, p.lin));
        auto* world = ensure_collision_world();
        geometry_->shapes.push_back(c);
        world->add(c.get());
        register_collider(i, c.get());
        return i;
    }
    void PhysicsWorld::step(double dt) {
        for (auto& b : bodies_)
            b.integrate_forces(dt, gravity);
        sync_collider_poses();
        detect_collisions();
        solver_.restitution = restitution;
        solver_.friction = friction;
        solver_.iterations = solver_iterations;
        solver_.prepare(contacts_);
        solver_.solve(dt);
        for (auto& b : bodies_)
            b.integrate_positions(dt);
        solver_.solve_positions();
        sync_colliders_after_step();
    }
    void PhysicsWorld::sync_colliders_after_step() {
        for (auto& [i, collider] : body_to_collider_) {
            if (i >= bodies_.size())
                continue;
            const auto& body = bodies_[i];
            collider->linear_velocity = body.linear_velocity;
            collider->angular_velocity = body.angular_velocity;
            // Attached shapes read the entity transform, which the scene writes
            // after step(). Only direct primitives moved with the solver.
            if (!body.is_static && !dynamic_cast<colliders::AttachedCollider*>(collider))
                sync_collider_pose(body, collider);
        }
    }
    void PhysicsWorld::sync_collider_poses() {
        for (auto& [i, c] : body_to_collider_)
            if (i < bodies_.size())
                sync_collider_pose(bodies_[i], c);
    }
    void PhysicsWorld::sync_collider_pose(const RigidBody& body, Collider* collider) {
        if (auto* primitive = dynamic_cast<colliders::ColliderPrimitive*>(collider)) {
            const Pose3 pose = body.shape_pose();
            primitive->transform = GeneralPose3(pose.ang, pose.lin, primitive->transform.scale);
        }
        if (geometry_->current)
            geometry_->current->update_pose(collider);
    }
    RigidBody* PhysicsWorld::find_body(Collider* c) {
        auto it = collider_to_body_.find(c);
        return it != collider_to_body_.end() && it->second < bodies_.size() ? &bodies_[it->second] : nullptr;
    }
    void PhysicsWorld::detect_collisions() {
        contacts_.clear();
        if (geometry_->current)
            for (const auto& patch : geometry_->current->detect_contacts()) {
                RigidBody* a = find_body(patch.collider_a);
                RigidBody* b = find_body(patch.collider_b);
                if (!a && !b)
                    continue;
                if ((!a || a->is_static) && (!b || b->is_static))
                    continue;
                for (const auto& point : patch.points) {
                    Contact c;
                    c.body_a = a;
                    c.body_b = b;
                    c.collider_a = patch.collider_a;
                    c.collider_b = patch.collider_b;
                    c.point = point.representative_point_world();
                    c.normal = patch.normal_world;
                    c.penetration = -point.signed_gap;
                    contacts_.push_back(c);
                }
            }
    }
} // namespace termin::physics
