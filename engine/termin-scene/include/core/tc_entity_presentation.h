#pragma once

#include "core/tc_entity_pool.h"

#ifdef __cplusplus
extern "C" {
#endif

// Temporarily suppress drawing and picking on a live subtree. Each successful
// push needs a matching pop on the same handle. Independent owners can overlap.
// Descendants follow parenting changes. Destruction or migration ends the hold.
// Ordinary visible/pickable setters still affect only the addressed entity.
TC_POOL_API bool tc_entity_push_presentation_hide(tc_entity_handle root);
TC_POOL_API bool tc_entity_pop_presentation_hide(tc_entity_handle root);

// Visible and pickable getters include temporary hides. Simulation, saves and
// clones can read the latest values supplied to the setters independently.
TC_POOL_API bool tc_entity_requested_visible(tc_entity_handle entity);
TC_POOL_API bool tc_entity_requested_pickable(tc_entity_handle entity);

#ifdef __cplusplus
}
#endif
