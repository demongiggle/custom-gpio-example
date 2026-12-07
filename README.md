# Custom GPIO example for Linux 6.6

A teaching example of exposing multiple fictional single-line MMIO GPIO
controllers through gpiolib with one reusable platform driver. The example
assigns `SYSPIO` to `0x05120000` and `SCAPIO` to `0x06110000`. **These are
example addresses and the shared register layout, compatible strings and pin
behavior are fictional. Do not load this unchanged on real hardware.** This is
a template, not a tested driver for a particular SoC or board.

## One driver, multiple instances

`gpio-example-mmio.c` contains one platform driver. Each Device Tree node with
compatible `example,fictional-mmio-gpio` creates a separate platform device;
probe allocates an independent `struct example_gpio`, lock, MMIO mapping and
one-line `gpio_chip` for each instance. The two sample nodes in
`gpio-example.dtsi` are:

| Node | Base | GPIO line name | Chip-relative offset |
| --- | --- | --- | --- |
| `syspio_gpio` | `0x05120000` | `syspio` | 0 |
| `scapio_gpio` | `0x06110000` | `scapio` | 0 |

Each instance appears as a separate `/dev/gpiochipN` when GPIO cdev is enabled;
the `N` values can change and are not assumed to match the table's order.
`gpioinfo` reveals each line name; `gpio-line-names` is a name, not a way to
change a controller's register layout. The platform driver's matching uses the
compatible string, and its MMIO base comes from the individual DT `reg`.

The example **assumes both controllers use the same bit and register layout**.
If the real controllers differ, implement variant-specific register operations
and select them through SoC-specific compatible strings and OF match data;
if they share one register block, model it as one controller (potentially with
multiple lines) or integrate with its actual owner, as appropriate. The old
`example,fictional-syspio-gpio` compatible remains supported for the previous
example; adapt actual hardware with its real compatible and binding.

## First determine the correct integration

1. Identify the SoC, pin/pad, pinmux function, register owner and access method
   (MMIO, regmap, firmware, etc.). Check the SoC manual and the existing pinctrl
   and GPIO drivers. If the pad is already represented by an existing GPIO
   controller, use that driver and configure pinmux/DT: another gpiochip is
   unnecessary. If a controller driver is missing this line, extending that
   driver may be the correct solution.
2. If the registers are shared with a syscon, pinctrl, or another driver, do
   **not** map the same resource twice or use this private lock to protect shared
   read-modify-write operations. Integrate with the owner, use a shared regmap
   with appropriate locking or hardware atomic set/clear registers. Firmware
   and other bus masters may need additional coordination.
3. Implement `struct gpio_chip`: register dynamically via
   `devm_gpiochip_add_data()`, implement direction/get/set and optional
   get_direction, and set `can_sleep` according to the actual bus. If access
   can sleep (e.g. I2C, SPI, some regmaps), use sleepable primitives and set it
   to true; do not use this raw spinlock/MMIO implementation.
4. Configure mux, input-enable, bias and drive strength via the existing
   pinctrl driver and DT where supported; enable any required clocks, resets,
   regulators and power domains and handle suspend/resume as needed.
5. Describe the controller in DT, enable kernel options and test via GPIO
   character device. For a Linux consumer driver use descriptor APIs such as
   `devm_gpiod_get()`. A GPIO line already requested by a kernel consumer
   cannot simultaneously be requested by userspace.

## Fictional register model used by the code

| Offset | Name | Assumed semantics |
| --- | --- | --- |
| 0x00 | DIR | bit 0: 1 output, 0 input; ordinary 32-bit R/W |
| 0x04 | OUT | bit 0: output latch; ordinary 32-bit R/W |
| 0x08 | IN | bit 0: physical pad level, including in output mode |

Registers are assumed exclusively owned, accessible without sleeping, and
32-bit little-endian. The output latch is written before output is enabled;
verify this ordering against the actual hardware. Raw spinlock serializes this
driver's RMW and direction changes only. It does not synchronize firmware or
other drivers. W1C, write-only and mixed side-effect registers cannot safely
use this RMW pattern. Pinmux, debounce, pull/open-drain configuration, clocks,
resets and power management are outside the example. The optional IRQ variant
is described below.

Replace the fictional compatible with a real SoC-specific compatible and document
the real binding, pinmux and address-cell layout. `gpio-example.dtsi` is a
fragment to be placed under the correct bus; do not include it unmodified. `gpio-line-names`
is for discovery, while offset `0` is local to this gpiochip, not a global GPIO
number.

## Kernel configuration

Build with the exact target Linux 6.6 kernel source/build output, matching
architecture, `.config`, compiler and module versioning. Typical options:

```text
CONFIG_GPIOLIB=y
CONFIG_GPIO_CDEV=y
CONFIG_OF=y
CONFIG_MODULES=y                 # for this out-of-tree module build
CONFIG_DEBUG_FS=y                # optional, for gpio debug information
```

GPIO cdev v2 is the recommended userspace interface. The old GPIO sysfs
interface is obsolete; do not rely on `/sys/class/gpio` for new development.
Other options and support depend on the target platform.

## Build and load

```sh
# On the target, if its matching prepared kernel build tree is installed:
make KDIR=/path/to/linux-6.6-build
# For cross-compilation, use the target kernel's prepared build output:
make KDIR=/path/to/linux-6.6-build ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu-
# After replacing the fictional hardware details and installing the target DT:
sudo insmod gpio-example-mmio.ko
dmesg | tail -n 30
gpiodetect
gpioinfo
```

`modules_prepare` may be sufficient for some builds. With
`CONFIG_MODVERSIONS=y`, use a fully built matching kernel with its
`Module.symvers`. For in-tree integration, add a Kconfig option and Makefile
entry under `drivers/gpio/`, and add the DT binding under
`Documentation/devicetree/bindings/gpio/`.

## Example userspace access

Find the actual chip and line with `gpiodetect` and `gpioinfo`; numbering can
change between boots. Commands vary by **libgpiod version**, not kernel version.
The following assume the desired line is on chip `gpiochipX`, offset 0 and the
line is free. First use `gpioinfo` to identify which chip owns `syspio` or
`scapio`.

```sh
# libgpiod 2.x
sudo gpioget -c gpiochipX 0
sudo gpioset -c gpiochipX 0=1
# libgpiod 1.x alternatives:
sudo gpioget gpiochipX 0
sudo gpioset --mode=wait gpiochipX 0=1
```

`gpioset` holds the requested line while it runs; stop it with Ctrl-C. Once the
request is released, its value/direction are not guaranteed to remain stable.
Drive an output only after checking board wiring, voltage and electrical limits.
Run `gpioset --help` on the target to confirm syntax and holding behavior.
For kernel consumers, active-low translation is managed by the GPIO descriptor
API; the driver callbacks here read/write physical values.

## Use a GPIO pin as an interrupt

Check the interrupt route in the SoC manual. The example covers two cases.

| Hardware route | Consumer's interrupt parent | Driver changes |
| --- | --- | --- |
| GIC sees the signal directly, after any SoC routing or polarity conversion | GIC | Configure the pinmux and describe the GIC IRQ in the consumer's Device Tree node |
| GPIO hardware detects the trigger and sends its own IRQ to the GIC | GPIO block | Register a GPIO irqchip and describe both the parent and child IRQs |

### Direct GIC route

If the GIC sees an active-high level and the SoC routes it to GIC SPI 42, put
these properties inside the peripheral's existing Device Tree node. Replace
42 with the SoC's GIC SPI number from its binding.

```dts
interrupt-parent = <&gic>;
interrupts = <GIC_SPI 42 IRQ_TYPE_LEVEL_HIGH>;
```

A standard ARM GIC SPI (Shared Peripheral Interrupt) supports high level or
rising edge. If the peripheral asserts low, the direct route needs supported
hardware polarity conversion, or a GPIO controller that can detect low level.
Setting the pin's GPIO polarity flag does not configure the interrupt
controller. A direct consumer-to-GIC mapping also does not add a GPIO line
event mapping for `gpiomon`.

### GPIO controller route

The IRQ-capable variant adds three illustrative 32-bit little-endian
registers to the base GPIO block. It assumes a dedicated, active-high
level parent IRQ and one child IRQ at GPIO offset 0.

| Offset | Register | Semantics |
| --- | --- | --- |
| 0x0c | IRQ_ENABLE | Write 1 to enable, or 0 to mask |
| 0x10 | IRQ_MODE | 0 disabled, 1 falling edge, 2 low level |
| 0x14 | IRQ_STATUS | Bit 0 reads enabled-and-pending. Writing 1 clears the edge latch even while masked. Level pending follows the input. |

`probe()` masks the hardware and configures `gpio_chip.irq` before registering
the chip. The child irqchip masks, unmasks, acknowledges and configures the
trigger. The chained parent handler checks pending status and dispatches
offset 0 through the GPIO IRQ domain. The target kernel needs
`CONFIG_GPIOLIB_IRQCHIP=y` for this variant. This internal option is selected by
supporting GPIO drivers. Select it from the driver's Kconfig entry if
integrating the variant in-tree.

For example, append this fragment at the DTS top level after including the
base `gpio-example.dtsi`. The GIC handle and SPI 42 are illustrative. Use the
GPIO block's actual parent IRQ.

```dts
#include <dt-bindings/interrupt-controller/arm-gic.h>

&scapio_gpio {
	compatible = "example,fictional-mmio-gpio-irq";
	reg = <0x06110000 0x18>;
	interrupt-parent = <&gic>;
	interrupts = <GIC_SPI 42 IRQ_TYPE_LEVEL_HIGH>;

	interrupt-controller;
	#address-cells = <0>;
	#interrupt-cells = <2>;
};
```

Put these properties inside the SPI peripheral's existing node if its IRQ is
wired to SCAPIO and stays low until the device is serviced.

```dts
interrupt-parent = <&scapio_gpio>;
interrupts = <0 IRQ_TYPE_LEVEL_LOW>;
```

The SPI core makes the IRQ available as `spi->irq` from the peripheral's
`interrupts` property. If handling the interrupt needs an SPI transaction, use
`devm_request_threaded_irq()` with a threaded handler and `IRQF_ONESHOT`.
For example, in the peripheral driver's probe after checking `spi->irq`:

```c
ret = devm_request_threaded_irq(&spi->dev, spi->irq, NULL,
			       peripheral_irq_thread, IRQF_ONESHOT,
			       dev_name(&spi->dev), state);
if (ret)
	return ret;
```

The handler must service the peripheral and clear its interrupt cause so the
line returns high. A low level that persists after unmasking can repeatedly
trigger the interrupt. The GIC parent type describes the GPIO controller's
output, while the child type describes the peripheral's signal at SCAPIO.

For a falling-edge test with libgpiod 2.x, leave the line free of kernel IRQ
consumers, identify its chip with `gpioinfo` and run
`gpiomon --edges=falling -c gpiochipX 0`. Monitor the real kernel consumer for
level-triggered operation, for example by checking `/proc/interrupts`.

## What to supply for a board-specific implementation

- SoC and board model, kernel 6.6 source/config, and an existing pinctrl/GPIO
  driver or Device Tree.
- Pin name, required mux mode, register base/offset, bit positions, register
  read/write semantics and access method; whether registers are shared.
- Direction/input/output behavior, voltage, pull/drive requirements, and
  whether an interrupt, suspend/resume or wakeup is required. For an IRQ, include
  the routing, parent IRQ number and how the peripheral deasserts the line.

## Verification and limitations

Build check targets Linux 6.6 headers/build tree. There is no hardware test in
this repository, and successful compilation does not validate register
semantics or electrical behavior. Test input/output and mux on the actual board
using a scope or logic analyzer, including safe output transitions and reboot.

References: [Linux 6.6 GPIO driver interface](https://www.kernel.org/doc/html/v6.6/driver-api/gpio/driver.html),
[GPIO consumer interface](https://www.kernel.org/doc/html/v6.6/driver-api/gpio/consumer.html),
[GPIO character device ABI](https://docs.kernel.org/userspace-api/gpio/chardev.html).
