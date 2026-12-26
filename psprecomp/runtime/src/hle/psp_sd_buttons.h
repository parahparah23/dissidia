// The buttons of a PspPrompts (psp_runtime.h) as the hints of the dialogs and the settings screen draw them (psp_savedata_dialog.h).
#pragma once
#include "psp_runtime.h"
#include "psp_savedata_dialog.h"

inline psp_sddialog::SdButtons psp_sd_buttons(const PspPrompts& p) {
    using psp_sddialog::SdButton;
    psp_sddialog::SdButtons out;   // the PSP's own
    if (p.style == PSP_PROMPT_PSP) return out;
    SdButton* const to[PSP_BTN_COUNT] = {&out.cross, &out.circle, &out.square, &out.triangle, &out.l, &out.r, &out.start, &out.select};   // the order of PspPromptButton
    static constexpr SdButton::Look kShape[4] = {SdButton::Cross, SdButton::Circle, SdButton::Square, SdButton::Triangle};   // PlayStation, by place
    for (int i = 0; i < PSP_BTN_COUNT; ++i) {
        const PspPromptLabel& b = p.button[i];
        if (b.pos == PSP_POS_NONE) continue;   // nothing presses it: the PSP's symbol stays
        const bool face = b.pos >= PSP_POS_SOUTH && b.pos <= PSP_POS_NORTH;
        *to[i] = {!face ? SdButton::Cap : p.style == PSP_PROMPT_PLAYSTATION ? kShape[b.pos] : SdButton::Letter, b.name};
    }
    out.marks = p.style != PSP_PROMPT_PLAYSTATION;
    out.keys = p.style == PSP_PROMPT_KEYBOARD;
    return out;
}
