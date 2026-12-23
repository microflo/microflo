/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2014-2017 Jon Nordby <jononor@gmail.com>
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 *
 * I/O backend for embedded Linux boards and SOCs, for example the
 * Raspberry PI and the BeagleBone Black. The legacy host transports
 * (serial, PTY, MQTT) were removed with the command stream. The FBP 2.0
 * runtime (doc/modernization.md M4) brings the transports back over
 * microReticulum.
 */

#include "microflo.h"

#include <string>
#include <algorithm>
#include <fstream>
#include <time.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

namespace {
    static const std::string SYS_GPIO_BASE = "/sys/class/gpio/";

    static inline std::string &rtrim(std::string &s) {
            s.erase(std::find_if(s.rbegin(), s.rend(), [](unsigned char c) { return std::isspace(c); }).base(), s.end());
            return s;
    }

    // PERFORMANCE: string-functions and file open/close for each I/O call. Consider capturing state in a class
    std::string read_sys_file(const std::string &path) {
        std::ifstream fs(path.c_str());
        if (!fs){
            return "";
        }
        std::string res;
        fs >> res; 
        fs.close();
        return res;
    }

    bool write_sys_file(const std::string &path, const std::string &value) {
        std::ofstream fs(path.c_str());
        if (!fs){
            return false;
        }
        fs << value;
        fs.close();
        return true;
    }


    timespec timespec_diff(timespec start, timespec end)
    {
        timespec temp;
        if ((end.tv_nsec-start.tv_nsec)<0) {
            temp.tv_sec = end.tv_sec-start.tv_sec-1;
            temp.tv_nsec = 1000000000+end.tv_nsec-start.tv_nsec;
        } else {
            temp.tv_sec = end.tv_sec-start.tv_sec;
            temp.tv_nsec = end.tv_nsec-start.tv_nsec;
        }
        return temp;
    }
}

/**
 * I/O backend for embedded Linux boards/SOCs, like Raspberry PI, BeagleBone Black etc
*/
class LinuxIO : public IO {

public:
    LinuxIO() {
        if (clock_gettime(CLOCK_MONOTONIC, &start_time) != 0) {
            MICROFLO_DEBUG(debug, DebugLevelError, DebugIoFailure);
        }
    }
    ~LinuxIO() {}

    // Serial
    // TODO: support serial
    virtual void SerialBegin(uint8_t serialDevice, int baudrate) {
        MICROFLO_DEBUG(debug, DebugLevelError, DebugIoOperationNotImplemented);
    }
    virtual long SerialDataAvailable(uint8_t serialDevice) {
        MICROFLO_DEBUG(debug, DebugLevelError, DebugIoOperationNotImplemented);
        return 0;
    }
    virtual unsigned char SerialRead(uint8_t serialDevice) {
        MICROFLO_DEBUG(debug, DebugLevelError, DebugIoOperationNotImplemented);
        return '\0';
    }
    virtual void SerialWrite(uint8_t serialDevice, unsigned char b) {
        MICROFLO_DEBUG(debug, DebugLevelError, DebugIoOperationNotImplemented);
    }

    // Pin config
    virtual void PinSetMode(MicroFlo::PinId pin, IO::PinMode mode) {
        if (!write_sys_file(SYS_GPIO_BASE+"export", std::to_string(pin))) {
            MICROFLO_DEBUG(debug, DebugLevelError, DebugIoFailure);
            return;
        }

        if (mode == IO::InputPin) {
            if (!write_sys_file(SYS_GPIO_BASE+"gpio"+std::to_string(pin)+"/direction", "in")) {
                MICROFLO_DEBUG(debug, DebugLevelError, DebugIoFailure);
            }
        } else if (mode == IO::OutputPin) {
            if (write_sys_file(SYS_GPIO_BASE+"gpio"+std::to_string(pin)+"/direction", "out")) {
                MICROFLO_DEBUG(debug, DebugLevelError, DebugIoFailure);
            }
        } else {
            MICROFLO_DEBUG(debug, DebugLevelError, DebugIoOperationNotImplemented);
        }
    }
    virtual void PinSetPullup(MicroFlo::PinId pin, IO::PullupMode mode) {
        // TODO: support pullup/pulldown config on common boards like RPi
        // Not exposed in sysfs, need to prod registers directly.
        // http://elinux.org/RPi_Low-level_peripherals#GPIO_Pull_Up.2FPull_Down_Register_Example
        MICROFLO_DEBUG(debug, DebugLevelError, DebugIoOperationNotImplemented);
    }

    // Digital
    virtual void DigitalWrite(MicroFlo::PinId pin, bool val) {
        return gpio_write(pin, val);
    }
    virtual bool DigitalRead(MicroFlo::PinId pin) {
        return gpio_read(pin);
    }

    // Analog
    virtual long AnalogRead(MicroFlo::PinId pin) {
        MICROFLO_DEBUG(debug, DebugLevelError, DebugIoOperationNotImplemented);
        return 0;
    }
    virtual void PwmWrite(MicroFlo::PinId pin, long dutyPercent) {
        MICROFLO_DEBUG(debug, DebugLevelError, DebugIoOperationNotImplemented);
    }

    // Timer
    virtual long TimerCurrentMs() {
        timespec current_time;
        if (clock_gettime(CLOCK_MONOTONIC, &current_time) != 0) {
            MICROFLO_DEBUG(debug, DebugLevelError, DebugIoFailure);
        }
        timespec since_start = timespec_diff(start_time, current_time);
        return (since_start.tv_sec*1000)+(since_start.tv_nsec/1000000);
    }

    virtual void AttachExternalInterrupt(uint8_t interrupt, IO::Interrupt::Mode mode,
                                        IOInterruptFunction func, void *user) {
        MICROFLO_DEBUG(debug, DebugLevelError, DebugIoOperationNotImplemented);
    }

private:
    // Assumes GPIO is set up as input
    bool gpio_read(int number){
        std::string path = SYS_GPIO_BASE + "gpio" + std::to_string(number) + "/value";
        std::string res = read_sys_file(path);
        if (res.empty()) {
            MICROFLO_DEBUG(debug, DebugLevelError, DebugIoFailure);
        }
        res = rtrim(res);
        return res == "1";
    }

    // Assumes GPIO is set up as output
    void gpio_write(int number, bool value){
        std::string path = SYS_GPIO_BASE + "gpio" + std::to_string(number) + "/value";
        if (!write_sys_file(path, value ? "1" : "0")) {
            MICROFLO_DEBUG(debug, DebugLevelError, DebugIoFailure);
        }
    }
private:
    struct timespec start_time;
};
