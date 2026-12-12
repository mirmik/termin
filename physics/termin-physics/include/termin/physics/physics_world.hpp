#pragma once

// @file physics_world.hpp
// @brief Простой игровой физический мир.
//
// Цикл симуляции (Semi-Implicit Euler):
// 1. integrate_forces - обновить скорости по силам
// 2. detect_collisions - найти контакты через CollisionWorld
// 3. solve_contacts - итеративно разрешить импульсами
// 4. integrate_positions - обновить позиции по скоростям
// 5. correct_positions - убрать остаточное проникновение
// 6. Обновить скорости коллайдеров, позы и границы прямых примитивов
//
// Один вызов step(dt) исполняет ровно один шаг. Время накапливает вызывающий.

#include <memory>
#include <termin/collision/collision_world.hpp>
#include <termin/geom/general_pose3.hpp>
#include <termin/geom/pose3.hpp>
#include <termin/geom/vec3.hpp>
#include <termin/physics/contact_solver.hpp>
#include <termin/physics/rigid_body.hpp>
#include <termin/physics/termin_physics_api.hpp>
#include <unordered_map>
#include <vector>

namespace termin {
    namespace physics {

        using colliders::BoxCollider;
        using colliders::Collider;
        using colliders::SphereCollider;
        using collision::CollisionWorld;
        using collision::ContactPatch;

        class TERMIN_PHYSICS_API PhysicsWorld {
        public:
            Vec3 gravity{0, 0, -9.81};
            int solver_iterations = 10;
            double restitution = 0.3;
            double friction = 0.5;

        private:
            std::vector<RigidBody> bodies_;
            std::unordered_map<Collider*, size_t> collider_to_body_;
            std::unordered_map<size_t, Collider*> body_to_collider_;
            // Keep the index and its registrations together across moves. Only
            // shapes created by add_box/add_sphere belong to this world.
            struct Geometry {
                std::unique_ptr<CollisionWorld> local;
                CollisionWorld* current = nullptr;
                std::vector<colliders::ColliderPtr> shapes;

                void detach() {
                    if (current)
                        for (const auto& shape : shapes)
                            current->remove(shape.get());
                }

                ~Geometry() {
                    detach();
                }
            };
            std::unique_ptr<Geometry> geometry_ = std::make_unique<Geometry>();
            std::vector<Contact> contacts_;
            ContactSolver solver_;

        public:
            // A borrowed world must remain alive while attached. Switching
            // worlds transfers owned shapes, not third-party registrations.
            void set_collision_world(CollisionWorld* cw);

            CollisionWorld* collision_world() const;

            CollisionWorld* ensure_collision_world();

            size_t add_body(const RigidBody& body);

            void reset_body_pose(size_t body_idx, const Pose3& shape_pose);

            void register_collider(size_t body_idx, Collider* collider);

            void unregister_collider(size_t body_idx);

            RigidBody& get_body(size_t idx) {
                return bodies_[idx];
            }
            const RigidBody& get_body(size_t idx) const {
                return bodies_[idx];
            }
            size_t body_count() const {
                return bodies_.size();
            }

            void clear();

            size_t add_box(const Vec3& size, double mass, const Pose3& pose, bool is_static = false);

            size_t add_sphere(double radius, double mass, const Pose3& pose, bool is_static = false);

            void step(double dt);

            const std::vector<Contact>& contacts() const {
                return contacts_;
            }
            std::vector<RigidBody>& bodies() {
                return bodies_;
            }
            const std::vector<RigidBody>& bodies() const {
                return bodies_;
            }

        private:
            void sync_colliders_after_step();
            void sync_collider_poses();
            void sync_collider_pose(const RigidBody& body, Collider* collider);

            RigidBody* find_body(Collider* collider);

            void detect_collisions();
        };

    } // namespace physics
} // namespace termin
