#include "cart_sys.h"
#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/pwm.h"
#include "n64.h"
#include "rgb_led.h"

#if defined(PICO_DEFAULT_LED_PIN) && (PICO_LED_WS2812 == 1)

static uint32_t T0;
static uint32_t T1;
static uint32_t pwm_buffer[8 * 3 + 1];

static void rgb2pwm(uint32_t rgb)
{
    uint32_t grb = ((rgb << 16) & 0xff000000) | (rgb & 0x00ff0000) | ((rgb & 0x000000ff) << 8);
    for (int i = 0; i < (8 * 3); i++) {
        if (grb & 0x80000000) {
            pwm_buffer[i] = T1 << 16;
        } else {
            pwm_buffer[i] = T0 << 16;
        }
        grb <<= 1;
    }
    pwm_buffer[3 * 8] = 0;
}

void set_rgb_led(uint32_t rgb)
{
    rgb2pwm(rgb);
    dma_channel_wait_for_finish_blocking(CART_DMA_RGB_LED);
    dma_channel_set_read_addr(CART_DMA_RGB_LED, pwm_buffer, true);
}

void init_rgb_led(void)
{
    gpio_set_function(PICO_DEFAULT_LED_PIN, GPIO_FUNC_PWM);
    int led_pwm_slice_num = pwm_gpio_to_slice_num(PICO_DEFAULT_LED_PIN);

    uint32_t clk_khz = clock_get_hz(clk_sys) / 1000u;
    const uint32_t pwm_wrap = 71u;
    /* 8.4 fixed-point clkdiv = round((clk * 16) / (800000 * pwm_wrap)) */
    const uint32_t target_khz = 800u * pwm_wrap;
    uint32_t div16 = (clk_khz * 16u + (target_khz / 2u)) / target_khz;

    pwm_config config = pwm_get_default_config();
    pwm_config_set_clkdiv_int_frac(&config, (uint8_t)(div16 >> 4), (uint8_t)(div16 & 0x0fu));
    pwm_config_set_wrap(&config, pwm_wrap);
    pwm_init(led_pwm_slice_num, &config, true);

    T0 = pwm_wrap * 33u / 100u;
    T1 = pwm_wrap - T0;

    rgb2pwm(0x000000);

    dma_channel_config pwm_dma_chan_config = dma_channel_get_default_config(CART_DMA_RGB_LED);
    channel_config_set_transfer_data_size(&pwm_dma_chan_config, DMA_SIZE_32);
    channel_config_set_read_increment(&pwm_dma_chan_config, true);
    channel_config_set_write_increment(&pwm_dma_chan_config, false);
    channel_config_set_dreq(&pwm_dma_chan_config, DREQ_PWM_WRAP0 + led_pwm_slice_num);

    dma_channel_configure(
        CART_DMA_RGB_LED,
        &pwm_dma_chan_config,
        &pwm_hw->slice[led_pwm_slice_num].cc,
        pwm_buffer,
        3 * 8 + 1,
        true
    );
}

#else

void set_rgb_led(uint32_t rgb)
{
}

void init_rgb_led(void)
{
}

#endif
