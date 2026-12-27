#pragma once

#include "display.h"
#include "logo.h"
#include "power.h"

void render_frame(struct display_ctx *d, struct logo_ctx *l,
                  const struct power_state *st, int anim_step);
