#pragma once

#include "render/tc_display_pool.h"
#include "render/tc_input_manager.h"
#include "render/tc_viewport_pool.h"

tc_input_manager* tc_display_input_router_create(tc_display_handle display);
void tc_display_input_router_detach_viewport(tc_input_manager* endpoint, tc_viewport_handle viewport);
void tc_display_input_router_destroy(tc_input_manager* endpoint);

// Moving keyboard focus between viewports does not cancel live touch contacts.
void tc_viewport_input_keyboard_focus_lost(tc_input_manager* manager);
