#pragma once

#include "ui/UiModel.h"
#include "ui/fonts/SairaCondMedium18.h"
#include "ui/fonts/SairaCondSemibold11.h"
#include "ui/fonts/SairaCondSemibold22.h"
#include "ui/fonts/SairaCondSemibold28.h"
#include "ui/fonts/SairaCondSemiboldTuner110.h"

#include <cstdint>
#include <cstring>
#include <string>

#include <lvgl.h>

namespace ardor::lvgl_ui {

inline constexpr int32_t kDesignWidth = 1280;
inline constexpr int32_t kDesignHeight = 720;
inline constexpr int kStatusBarHeight = 48;
inline constexpr int kHeaderButtonHeight = 60;
inline constexpr int kHeaderBlocksButtonWidth = 164;
inline constexpr int kBlockDrawerWidth = 480;

struct PanelPalette {
  std::uint32_t plate, plate2, plate3;
  std::uint32_t engrave, engraveLo, engraveOff, rule;
  std::uint32_t lamp, warn, faultLine, faultText;
  std::uint32_t laneL, laneR;
  std::uint32_t family[6];
  // Lamp Black extras: a raised plate for selected chips and segments, the
  // ink printed on the flooded lamp, the destructive-action pair, the hard
  // lift shadow under a selected card, and the ink printed on a warn tag.
  std::uint32_t plateHi, lampInk, dangerText, dangerRule, shadow, warnInk;
};

const PanelPalette& palette();
const PanelPalette& palette(PaletteId id);
void setPalette(PaletteId id);

// Named semantic tokens keep the retained views compact. They are refreshed
// together by setPalette(), so a scene rebuild cannot mix palette values.
extern std::uint32_t bg, panel, panelAlt, text, muted, disabled, rule;
extern std::uint32_t lamp, warning, danger, laneL, laneR;
extern std::uint32_t plateHi, lampInk, dangerText, dangerRule, liftShadow, warnInk;

void setText(lv_obj_t* object, int color = text,
             const lv_font_t* font = &ardor_font_saira_cond_medium_18);
void styleSurface(lv_obj_t* object, int color = panel);
lv_obj_t* label(lv_obj_t* parent, const std::string& value, lv_align_t align,
                int x, int y,
                const lv_font_t* font = &ardor_font_saira_cond_medium_18,
                int color = text);
lv_obj_t* button(lv_obj_t* parent, const std::string& value);

// Family colour for a block type or drawer filter key (amp, cabinet, utility,
// modulation, delay, reverb). Unknown keys fall back to engraved secondary text.
int categoryColor(const std::string& key);

// The redesign renders every on-panel string in caps (engraved-plate
// convention); LVGL has no CSS text-transform equivalent, so callers
// uppercase the text itself before handing it to label()/lv_label_set_text().
std::string uppercase(std::string value);

// Avoids LVGL's unconditional label invalidation (and full-frame fbdev
// software rotation on the Pi) when periodic sync ticks write unchanged text.
inline bool setLabelTextIfChanged(lv_obj_t* object, const char* value)
{
  if (!object || !value) return false;
  const char* current = lv_label_get_text(object);
  if (current && std::strcmp(current, value) == 0) return false;
  lv_label_set_text(object, value);
  return true;
}

inline bool setLabelTextIfChanged(lv_obj_t* object, const std::string& value)
{
  return setLabelTextIfChanged(object, value.c_str());
}

inline void setHiddenIfChanged(lv_obj_t* object, bool hidden)
{
  if (!object) return;
  const bool currentlyHidden = lv_obj_has_flag(object, LV_OBJ_FLAG_HIDDEN);
  if (currentlyHidden == hidden) return;
  if (hidden) lv_obj_add_flag(object, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_remove_flag(object, LV_OBJ_FLAG_HIDDEN);
}

} // namespace ardor::lvgl_ui
