// SPDX-License-Identifier: Apache-2.0
#define CAP_MIC_SELFTEST
#define CAP_LIVE_MIC
#define CAP_HOME_UI
#define main pcm_tests
#define cap_read pcm_test_read
#include "../probe/interaction/capture.c"
#undef cap_read
#undef main
#include "../probe/interaction/ui.c"
#include <assert.h>

int main(void)
{
    fake_clear();
    fake_ms = 1;
    fake_amp = 0;
    assert(ui_mic_update(1) && home_mic_state == HOME_MIC_LIVE);
    assert(!home_wave(286, 108, 0));
    fake_amp = 16384;
    assert(ui_mic_update(1) && home_wave(286, 108, 0));
    assert(!home_wave(286, 125, 0));
    fake_amp = 32767;
    assert(ui_mic_update(1) && home_wave(286, 125, 0));
    assert(cap_buf_is_zero());
    fake_data = 0;
    fake_ms += 100;
    assert(!ui_mic_update(1) && !cap_mic_fresh());
    assert(!home_wave(252, 125, 0));
    fake_ms += 901;
    assert(ui_mic_update(1) && home_mic_state == HOME_MIC_ERR);
    assert(!home_wave(286, 108, 0) && fake_closes == 1);
    assert(!ui_mic_update(1) && fake_opens == 1);
    assert(ui_mic_update(0) && home_mic_state == HOME_MIC_OFF);
    fake_data = 1;
    assert(ui_mic_update(1) && fake_opens == 2);
    assert(ui_mic_update(0) && fake_closes == 2 && cap_buf_is_zero());
    assert(cap_log_is("capmic stage=2 periods=4 low=254 high=254\n"));
    fake_ms = ~0ull;
    assert(ui_mic_update(1) && home_mic_state == HOME_MIC_ERR);
    assert(fake_closes == 3);
    puts("OK");
    return 0;
}
