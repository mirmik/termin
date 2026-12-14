#pragma once

#include <termin_scene/internal/tc_scene_candidate.h>
#include <utility>

namespace termin {

    // The owner can move with the right to access the scene. The caller must
    // serialize final disposal with scene pool mutations, including on error.
    class SceneCandidate {
    public:
        explicit SceneCandidate(const char* name = nullptr) noexcept : _owner(tc_scene_candidate_create(name)) {}
        ~SceneCandidate() { reset(); }
        SceneCandidate(const SceneCandidate&) = delete;
        SceneCandidate& operator=(const SceneCandidate&) = delete;
        SceneCandidate(SceneCandidate&& other) noexcept : _owner(other.take()) {}
        SceneCandidate& operator=(SceneCandidate&& other) noexcept {
            if (this != &other) {
                reset();
                _owner = other.take();
            }
            return *this;
        }

        tc_scene_handle handle() const noexcept { return _owner.handle; }

        void reset() noexcept {
            if (tc_scene_handle_valid(handle())) tc_scene_candidate_discard(&_owner);
        }

    private:
        friend class SceneManager;
        tc_scene_candidate _owner;

        tc_scene_candidate take() noexcept {
            return std::exchange(_owner, tc_scene_candidate{TC_SCENE_HANDLE_INVALID, 0});
        }
        bool publish() noexcept { return tc_scene_candidate_publish(&_owner); }
    };

} // namespace termin
