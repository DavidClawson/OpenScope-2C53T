/* Lend the scope to another screen. See scope_loan.h. */
#include "scope_loan.h"
#include "fpga.h"
#include "scope_state.h"
#include "trig_level.h"

static bool channel_apply(uint8_t i, const channel_state_t *c)
{
    const bool range = fpga_apply_vdiv((uint8_t)(i + 1u), c->vdiv_idx);
    return fpga_apply_coupling(i, (uint8_t)c->coupling) && range;
}

/* Everything scope_state says, to the hardware. */
static bool apply_all(void)
{
    scope_state_t *ss = scope_state_get();
    const int32_t q4 = trig_level_q4(ss->trigger.level, ss->trigger.fine);
    bool ok = channel_apply(0, &ss->ch1);
    ok = channel_apply(1, &ss->ch2) && ok;
    fpga_apply_channel_routing();
    ok = fpga_apply_timebase(ss->timebase_idx) && ok;
    ok = fpga_apply_trigger_source((uint8_t)ss->trigger.source) && ok;
    return fpga_apply_trigger_q4(q4) && ok;
}

bool scope_lend(const scope_loan_t *want)
{
    scope_state_borrow();
    scope_state_t *ss = scope_state_get();
    channel_state_t *c = want->ch == 2 ? &ss->ch2 : &ss->ch1;
    ss->ch1.enabled = ss->ch2.enabled = false;
    c->enabled      = true;
    c->vdiv_idx     = want->vdiv;
    c->coupling     = (coupling_t)want->coupling;
    ss->timebase_idx    = want->timebase;
    ss->trigger.mode    = TRIG_AUTO;
    ss->trigger.edge    = TRIG_RISING;
    ss->trigger.source  = want->ch == 2 ? TRIG_SRC_CH2 : TRIG_SRC_CH1;
    ss->trigger.level   = 0;
    ss->trigger.fine    = 0;
    ss->running         = true;
    return apply_all();
}

bool scope_loan_range(uint8_t ch, uint8_t vdiv)
{
    scope_state_t *ss = scope_state_get();
    if (!fpga_apply_vdiv(ch, vdiv)) return false;
    (ch == 2 ? &ss->ch2 : &ss->ch1)->vdiv_idx = vdiv;
    return true;
}

bool scope_loan_level(int32_t q4) { return fpga_apply_trigger_q4(q4); }

bool scope_return(void)
{
    scope_state_give_back();
    return apply_all();
}
