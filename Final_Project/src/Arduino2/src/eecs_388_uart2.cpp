/******************************************************************************
 *   Header Includes
 *******************************************************************************/
#include <Arduino.h>
#include <stdint.h>
#include <stdio.h>
#include <Servo.h>
#include "eecs_388_lib2.h"
#include <Wire.h>
/******************************************************************************
 *   Function: setup() - Initializes the Arduino System
 *      Pre condition:
 *          Hardware must be properly connected (LEDS, RX/TX from arduino1)
 *      Post condition:
 *          Runs initialization calls one time on power up
 *			UART is initialized
 *          Input/Output (IO) pins are configured for LEDs
 *******************************************************************************/


static const uint8_t steering_angles[] = {10, 25, 75, 45, 100, 40, 125, 15, 150, 50, 170};
static const unsigned long steering_interval_ms = 1000UL;
static Servo steering_servo;
static uint8_t steering_index = 0;
static unsigned long last_steering_update = 0;
static bool steering_active = false;

static void update_steering()
{
if (!steering_active)
    {
    return;
    }
unsigned long now = millis();
if (now - last_steering_update >= steering_interval_ms)
    {
    steering_index = (steering_index + 1) % (sizeof(steering_angles) / sizeof(steering_angles[0]));
    steering_servo.write(steering_angles[steering_index]);
    last_steering_update = now;
    }
}

static void stop_steering()
{
    if (steering_active)
    {
        steering_servo.detach();
        steering_active = false;
    }
}

static void resume_steering()
{
    if (!steering_active)
    {
        steering_servo.attach(GPIO_9);
        steering_servo.write(steering_angles[steering_index]);
        last_steering_update = millis();
        steering_active = true;
    }
}

static char ser_read_with_steering()
{
while (!(UCSR0A & (1 << RXC0)))
    {
    update_steering();
    }
return ser_read();
}

static uint16_t read_distance()
{
    uint8_t previous = 0;

    while (true)
    {
        uint8_t current = (uint8_t)ser_read_with_steering();
        if (previous == 0xA5 && current == 0x5A)
        {
            uint8_t distance_low = (uint8_t)ser_read_with_steering();
            uint8_t distance_high = (uint8_t)ser_read_with_steering();
            uint8_t checksum = (uint8_t)ser_read_with_steering();
            uint8_t expected_checksum =
                (uint8_t)(0xA5 + 0x5A + distance_low + distance_high);

            if (checksum == expected_checksum)
            {
                return ((uint16_t)distance_high << 8) | distance_low;
            }

            previous = (checksum == 0xA5) ? 0xA5 : 0;
        }
        else
        {
            previous = (current == 0xA5) ? 0xA5 : 0;
        }
    }
}

static void print_distance(uint16_t distance)
{
    char output[20];
    snprintf(output, sizeof(output), "Distance: %u cm", (unsigned int)distance);
    ser_printline(output);
}
static const uint8_t BMP180_ADDRESS = 0x77;
static bool bmp180_ready = false;

struct bmp180_calibration
{
    uint16_t ac5;
    uint16_t ac6;
    int16_t mc;
    int16_t md;
};

static bmp180_calibration bmp180_cal;

static bool bmp180_read_registers(uint8_t reg, uint8_t *data, uint8_t length)
{
    Wire.beginTransmission(BMP180_ADDRESS);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0 ||
        Wire.requestFrom(BMP180_ADDRESS, length) != length)
    {
        return false;
    }

    for (uint8_t i = 0; i < length; ++i)
    {
        data[i] = (uint8_t)Wire.read();
    }
    return true;
}

static bool bmp180_write_register(uint8_t reg, uint8_t value)
{
    Wire.beginTransmission(BMP180_ADDRESS);
    Wire.write(reg);
    Wire.write(value);
    return Wire.endTransmission() == 0;
}

static bool bmp180_initialize()
{
    uint8_t id;
    uint8_t calibration[22];
    if (!bmp180_read_registers(0xD0, &id, 1) || id != 0x55 ||
        !bmp180_read_registers(0xAA, calibration, sizeof(calibration)))
    {
        return false;
    }

    bmp180_cal.ac5 = ((uint16_t)calibration[8] << 8) | calibration[9];
    bmp180_cal.ac6 = ((uint16_t)calibration[10] << 8) | calibration[11];
    bmp180_cal.mc = (int16_t)(((uint16_t)calibration[18] << 8) | calibration[19]);
    bmp180_cal.md = (int16_t)(((uint16_t)calibration[20] << 8) | calibration[21]);
    return true;
}

static bool bmp180_read_temperature(int32_t *temperature_tenths_c)
{
    uint8_t raw_temperature[2];
    if (!bmp180_write_register(0xF4, 0x2E))
    {
        return false;
    }
    delay(5);
    if (!bmp180_read_registers(0xF6, raw_temperature, sizeof(raw_temperature)))
    {
        return false;
    }

    int32_t uncompensated = ((uint16_t)raw_temperature[0] << 8) | raw_temperature[1];
    int32_t x1 = ((uncompensated - (int32_t)bmp180_cal.ac6) * bmp180_cal.ac5) >> 15;
    int32_t denominator = x1 + bmp180_cal.md;
    if (denominator == 0)
    {
        return false;
    }

    int32_t x2 = ((int32_t)bmp180_cal.mc * 2048) / denominator;
    *temperature_tenths_c = (x1 + x2 + 8) >> 4;
    return true;
}

static void print_temperature(int32_t temperature_tenths_c)
{
    int32_t temperature_tenths_f = (temperature_tenths_c * 9) / 5 + 320;
    int32_t magnitude = temperature_tenths_f < 0 ? -temperature_tenths_f : temperature_tenths_f;
    char output[32];
    snprintf(output, sizeof(output), "Temperature: %s%ld.%ld F",
             temperature_tenths_f < 0 ? "-" : "",
             (long)(magnitude / 10), (long)(magnitude % 10));
    ser_printline(output);
}

static void update_temperature_led(int32_t temperature_tenths_c)
{
    int32_t temperature_tenths_f = (temperature_tenths_c * 9) / 5 + 320;

    if (temperature_tenths_f < 700)
    {
        gpio_write(GPIO_4, OFF);
        gpio_write(GPIO_3, OFF);
        gpio_write(GPIO_2, ON);
    }
    else if (temperature_tenths_f <= 800 && temperature_tenths_f >= 700)
    {
        gpio_write(GPIO_4, OFF);
        gpio_write(GPIO_3, ON);
        gpio_write(GPIO_2, OFF);
    }
    else //red
    {
        gpio_write(GPIO_4, ON);
        gpio_write(GPIO_3, OFF);
        gpio_write(GPIO_2, OFF);
    }
}

static void update_servo_temperature_safety(int32_t temperature_tenths_c)
{
    int32_t temperature_tenths_f = (temperature_tenths_c * 9) / 5 + 320;

    if (temperature_tenths_f > 800)
    {
        stop_steering();
        return;
    }

    resume_steering();
}

void setup()
{
    uart_init();
    Wire.begin();
    bmp180_ready = bmp180_initialize();
    if (!bmp180_ready)
    {
        ser_printline("BMP180 initialization failed");
    }
    gpio_mode(GPIO_13, GPIO_OUTPUT);
    gpio_mode(GPIO_12, GPIO_OUTPUT);
    gpio_mode(GPIO_11, GPIO_OUTPUT);
    gpio_mode(GPIO_4, GPIO_OUTPUT);
    gpio_mode(GPIO_3, GPIO_OUTPUT);
    gpio_mode(GPIO_2, GPIO_OUTPUT);
    gpio_write(GPIO_4, OFF);
    gpio_write(GPIO_3, OFF);
    gpio_write(GPIO_2, OFF);

    if (bmp180_ready)
    {
        resume_steering();
    }
    else
    {
        stop_steering();
    }

    return;
}

/******************************************************************************
 *   Function: loop() - Main execution loop
 *      Pre condition:
 *          setup() has been executed and system is initialized
 *      Post condition:
 *          Performs a single iteration of the system's function
 *          Repeates indefinetely unless the board is reset or powered off
 *******************************************************************************/
void loop()
{
    uint16_t distance = read_distance();
    static uint8_t frames_since_print = 0;
    static unsigned long last_temperature_print = 0;

    if (++frames_since_print >= 10)
    {
        frames_since_print = 0;
        print_distance(distance);
    }

    if (bmp180_ready && millis() - last_temperature_print >= 1000UL)
    {
        int32_t temperature_tenths_c;
        if (bmp180_read_temperature(&temperature_tenths_c))
        {
            print_temperature(temperature_tenths_c);
            update_temperature_led(temperature_tenths_c);
            update_servo_temperature_safety(temperature_tenths_c);
        }
        else
        {
            ser_printline("BMP180 temperature read failed");
            stop_steering();
        }
        last_temperature_print = millis();
    }
    //green
    if (distance > 200)
    {
        gpio_write(GPIO_13, OFF);
        gpio_write(GPIO_12, ON);
        gpio_write(GPIO_11, OFF);
    }
    //yellow
    else if (distance > 100)
    {
        gpio_write(GPIO_13, ON);
        gpio_write(GPIO_12, ON);
        gpio_write(GPIO_11, OFF);
    }
    //red
    else if (distance > 60)
    {
        gpio_write(GPIO_13, ON);
        gpio_write(GPIO_12, OFF);
        gpio_write(GPIO_11, OFF);
    }
    //flashing red
    else
    {
        static uint8_t flash_state = OFF;
        static unsigned long last_flash_time = 0;
        unsigned long now = millis();

        if (now - last_flash_time >= 100UL)
        {
            flash_state = !flash_state;
            last_flash_time = now;
        }

        gpio_write(GPIO_13, flash_state);
        gpio_write(GPIO_12, OFF);
        gpio_write(GPIO_11, OFF);
    }

    return;
}
