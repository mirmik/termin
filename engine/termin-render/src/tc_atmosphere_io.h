#pragma once

#include "core/tc_atmosphere.h"
#include <tcbase/tc_value.h>

tc_value tc_atmosphere_serialize(const tc_atmosphere* atmosphere);
bool tc_atmosphere_deserialize(tc_value* data, tc_atmosphere* out);
