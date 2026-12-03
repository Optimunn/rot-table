#include "pico/stdlib.h"
#include "hardware/pwm.h"
#include "hardware/clocks.h"
#include "pico-ssd1306/ssd1306.h"
#include "pico-ssd1306/textRenderer/TextRenderer.h"
#include "hardware/i2c.h"
#include "hardware/timer.h"
#include "hardware/irq.h"

typedef enum click_e
{
    NO_CLICK,
    SHORT_CLICK,
    LONG_CLICK
} click_t;

#define ALARM_NUM_0 0
#define ALARM_IRQ_0 TIMER_IRQ_0 // IRQ для Alarm 0
#define INTERVAL_US_0 1000      // 1000

#define ALARM_NUM_1 1
#define ALARM_IRQ_1 TIMER_IRQ_1 // IRQ для Alarm 1
#define INTERVAL_US_1 10000     // 10000

#define PIN_SDA 4
#define PIN_SCL 5

#define PIN_PWM 2
#define PIN_EN 14
#define PIN_DIR 15

#define PIN_BTN 8
#define PIN_ZERO 7
#define PIN_BT2 6

#define STEP_IN_ONE 20
#define DMC_FOR_UP 10

#define DIV 16
#define DIV_ADD DIV
#define STEP_NUM STEP_IN_ONE *DIV

#define DELAY_D 100 * 1000

#define COUNT_MIN 10
#define COUNT_MAX 350
#define COUNT_STEP 1

void set_pwm_freq_50_duty(uint pin, uint32_t freq);
void ret_float_array(char *const output, const uint16_t value);
void setup_two_hardware_timers(void);

static void pin_set_s(uint gpio, uint s)
{
    gpio_init(gpio);
    gpio_set_dir(gpio, GPIO_OUT);
    gpio_put(gpio, s);
}

static void pin_button_s(uint gpio)
{
    gpio_init(gpio);
    gpio_set_dir(gpio, GPIO_IN);
    gpio_pull_up(gpio);
}

volatile uint16_t target_freq = 30;
volatile uint16_t prom_freq = 30;
uint32_t cur_steps = STEP_NUM * DMC_FOR_UP;
uint32_t set_steps = 0;

uint16_t button_tick, button2_tick = 0;
click_t active_button, active2_button = NO_CLICK;

uint8_t sleep_state, sleep_lock, div_add = 0;

static void alarm_irq_handler_0(void)
{
    hw_clear_bits(&timer_hw->intr, 1u << ALARM_NUM_0);
    // --- Ваш код для первого таймера ---
    if (cur_steps != set_steps)
    {
        (cur_steps < set_steps) ? (cur_steps += div_add) : (cur_steps -= div_add);
        set_pwm_freq_50_duty(PIN_PWM, cur_steps);
    }
    if (sleep_lock && target_freq == cur_steps / STEP_IN_ONE / DIV)
    {
        sleep_state = 1;
        sleep_lock = 0;
        gpio_put(PIN_EN, 1);
    }

    // 2. Перезаряжаем Alarm 0 на следующий интервал
    uint64_t target = timer_hw->timerawl + INTERVAL_US_0;
    timer_hw->alarm[ALARM_NUM_0] = (uint32_t)target;
}

static void alarm_irq_handler_1(void)
{
    hw_clear_bits(&timer_hw->intr, 1u << ALARM_NUM_1);
    // --- Ваш код для второго таймера ---
    if (!sleep_state && !sleep_lock)
        gpio_get(PIN_BTN) ? button_tick = 0 : button_tick++;
    gpio_get(PIN_BT2) ? button2_tick = 0 : button2_tick++;

    if (button_tick > 40)
        active_button = LONG_CLICK;
    else if (button_tick > 4)
        active_button = SHORT_CLICK;

    if (button2_tick > 40)
        active2_button = LONG_CLICK;
    else if (button2_tick > 4)
        active2_button = SHORT_CLICK;

    auto add_cnt = []()
    {
        prom_freq += COUNT_STEP;
        prom_freq > COUNT_MAX ? prom_freq = COUNT_MIN : prom_freq;
    };

    if (active_button == SHORT_CLICK && !button_tick)
    {
        active_button = NO_CLICK;
        add_cnt();
    }
    else if (active_button == LONG_CLICK)
    {
        active_button = NO_CLICK;
        add_cnt();
    }

    if (active2_button == SHORT_CLICK && !button2_tick)
    {
        if (!sleep_state)
        {
            active2_button = NO_CLICK;
            target_freq = prom_freq;
            set_steps = STEP_NUM * target_freq;
        }
    }
    else if (active2_button == LONG_CLICK && !button2_tick)
    {
        active2_button = NO_CLICK;
        if (sleep_state)
        {
            target_freq = prom_freq;
            sleep_state = 0;
            set_steps = STEP_NUM * target_freq;
            div_add = DIV_ADD;
            gpio_put(PIN_EN, 0);
        }
        else
        {
            prom_freq = cur_steps / STEP_IN_ONE / DIV;
            target_freq = 10;
            sleep_lock = 1;
            div_add = DIV_ADD << 1;
            set_steps = STEP_NUM * target_freq;
        }
    }

    // 2. Перезаряжаем Alarm 1 на следующий интервал
    uint64_t target = timer_hw->timerawl + INTERVAL_US_1;
    timer_hw->alarm[ALARM_NUM_1] = (uint32_t)target;
}

namespace ps06 = pico_ssd1306;

int main()
{
    stdio_init_all();
    busy_wait_ms(100);

    setup_two_hardware_timers();
    set_steps = STEP_NUM * DMC_FOR_UP;
    cur_steps = STEP_NUM * DMC_FOR_UP;
    div_add = DIV_ADD;

    gpio_set_function(PIN_PWM, GPIO_FUNC_PWM);

    pin_button_s(PIN_BTN);
    pin_button_s(PIN_BT2);
    pin_set_s(PIN_ZERO, 0);
    pin_set_s(PIN_DIR, 0);

    sleep_state = 1;
    pin_set_s(PIN_EN, 1);

    i2c_init(i2c0, 1500000);
    gpio_set_function(PIN_SDA, GPIO_FUNC_I2C);
    gpio_set_function(PIN_SCL, GPIO_FUNC_I2C);
    gpio_pull_up(PIN_SDA);
    gpio_pull_up(PIN_SCL);

    ps06::SSD1306 display = ps06::SSD1306(i2c0, 0x3C, ps06::Size::W128xH32);

    display.setOrientation(1);
    // ps06::drawText(&display, font_16x32, "TEST", 0, 0);
    // display.sendBuffer();
    // busy_wait_us(1000000);

    char dta_[5] = "3.00";
    uint64_t time_display = time_us_64();

    for (;;)
    {
        if ((time_us_64() - time_display) > (const uint32_t)DELAY_D)
        {
            time_display = time_us_64();

            // uint32_t l = time_us_32();
            display.clear();

            if (sleep_state)
            {
                ps06::drawText(&display, font_12x16, "STOPED...", 0, 0);
            }
            else
            {
                ret_float_array(dta_, prom_freq);
                ps06::drawText(&display, font_8x8, "SET :", 0, 2);
                ps06::drawText(&display, font_12x16, dta_, 42, 0);
                ps06::drawText(&display, font_8x8, "/SEC", 96, 0);
                uint16_t st = cur_steps / STEP_IN_ONE / DIV;
                ret_float_array(dta_, st);
                ps06::drawText(&display, font_8x8, "REAL:", 0, 18);
                ps06::drawText(&display, font_12x16, dta_, 42, 16);
                ps06::drawText(&display, font_8x8, "/SEC", 96, 16);
            }
            // printf("t %u\n", time_us_32()-l);
            display.sendBuffer();
        }
    }
}

void set_pwm_freq_50_duty(uint pin, uint32_t freq)
{
    uint slice_num = pwm_gpio_to_slice_num(pin);
    uint32_t sys_clk = clock_get_hz(clk_sys);
    float ideal_period = (float)sys_clk / freq;
    float div = 1.0f;
    uint32_t wrap_val = 0;
    if (ideal_period < 2.0f)
    {
        ideal_period = 2.0f;
    }
    while (1)
    {
        float period_ticks = ideal_period / div;
        if (period_ticks <= 65536.0f)
        {
            wrap_val = (uint32_t)(period_ticks)-1;
            break;
        }
        div += 1.0f;
        if (div > 255.0f)
        {
            div = 255.0f;
            wrap_val = 65535;
            break;
        }
    }
    pwm_set_clkdiv(slice_num, div);
    pwm_set_wrap(slice_num, wrap_val);
    uint16_t level = (wrap_val + 1) / 2;
    pwm_set_gpio_level(pin, level);
    pwm_set_enabled(slice_num, true);
}

void setup_two_hardware_timers(void)
{
    hardware_alarm_claim(ALARM_NUM_0);
    hw_set_bits(&timer_hw->inte, 1u << ALARM_NUM_0);
    irq_set_exclusive_handler(ALARM_IRQ_0, alarm_irq_handler_0);
    irq_set_enabled(ALARM_IRQ_0, true);
    timer_hw->alarm[ALARM_NUM_0] = (uint32_t)(timer_hw->timerawl + INTERVAL_US_0);

    hardware_alarm_claim(ALARM_NUM_1);
    hw_set_bits(&timer_hw->inte, 1u << ALARM_NUM_1);
    irq_set_exclusive_handler(ALARM_IRQ_1, alarm_irq_handler_1);
    irq_set_enabled(ALARM_IRQ_1, true);
    timer_hw->alarm[ALARM_NUM_1] = (uint32_t)(timer_hw->timerawl + INTERVAL_US_1);
}

void ret_float_array(char *const output, const uint16_t value)
{
    uint8_t q = (uint8_t)(value / 10);
    uint8_t r = (uint8_t)(value - q * 10);

    if (value < 100)
    {
        output[0] = '0' + q;
        output[1] = '.';
        output[2] = '0' + r;
        output[3] = '0';
    }
    else
    {
        if (q >= 30)
        {
            output[0] = '3';
            output[1] = '0' + (q - 30);
        }
        else if (q >= 20)
        {
            output[0] = '2';
            output[1] = '0' + (q - 20);
        }
        else
        {
            output[0] = '1';
            output[1] = '0' + (q - 10);
        }
        output[2] = '.';
        output[3] = '0' + r;
    }
    output[4] = '\0';
}