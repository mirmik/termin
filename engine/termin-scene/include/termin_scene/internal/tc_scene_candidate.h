#pragma once

#include "core/tc_scene_pool.h"
#include "termin_scene/termin_scene.h"

#ifdef __cplusplus
extern "C" {
#endif

// Sole owner of an unpublished INACTIVE scene. Transfer, never copy. The
// embedded handle can be borrowed for scene-local operations. Allocation,
// publication and discard are serialized with other pool mutations. Return
// exclusive access to the caller of publish/discard before either operation.
typedef struct tc_scene_candidate {
    tc_scene_handle handle;
    uint64_t owner_id; // Opaque. A borrowed handle alone cannot confer ownership.
} tc_scene_candidate;

TERMIN_SCENE_API tc_scene_candidate tc_scene_candidate_create(const char* name);

// Success consumes the owner. Save a borrowed handle before publication.
// Publication makes that handle subject to normal tc_scene_free rules.
TERMIN_SCENE_API bool tc_scene_candidate_publish(tc_scene_candidate* owner);
TERMIN_SCENE_API bool tc_scene_candidate_discard(tc_scene_candidate* owner);

// Bootstrap must keep all services alive until every private owner is gone.
TERMIN_SCENE_API size_t tc_scene_pool_live_count(void);
TERMIN_SCENE_API bool tc_scene_pool_try_shutdown(void);

#ifdef __cplusplus
}
#endif
