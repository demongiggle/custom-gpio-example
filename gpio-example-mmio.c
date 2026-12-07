// SPDX-License-Identifier: GPL-2.0-only
/*
 * Fictional reusable one-line MMIO GPIO controller for Linux 6.6.
 * All offsets, bits, and register semantics MUST be replaced for real hardware.
 */
#include <linux/bitops.h>
#include <linux/err.h>
#include <linux/errno.h>
#include <linux/gpio/driver.h>
#include <linux/io.h>
#include <linux/ioport.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/spinlock.h>

/* Fictional 32-bit little-endian registers, ordinary read/write. */
#define EXAMPLE_DIR        0x00 /* bit 0: 1 = output, 0 = input */
#define EXAMPLE_OUT        0x04 /* bit 0: output latch */
#define EXAMPLE_IN         0x08 /* bit 0: physical pad input */
#define EXAMPLE_REG_SIZE   0x0c
#define EXAMPLE_BIT        BIT(0)

struct example_gpio {
	void __iomem *base;
	struct gpio_chip chip;
	/* Serializes RMW by this driver only; it does not protect other drivers. */
	raw_spinlock_t lock;
};

static void example_gpio_update_bit(struct example_gpio *gpio, unsigned int reg,
			      bool set)
{
	u32 value = readl(gpio->base + reg);

	value = set ? value | EXAMPLE_BIT : value & ~EXAMPLE_BIT;
	writel(value, gpio->base + reg);
}

static int example_gpio_get_direction(struct gpio_chip *chip, unsigned int offset)
{
	struct example_gpio *gpio = gpiochip_get_data(chip);

	return (readl(gpio->base + EXAMPLE_DIR) & EXAMPLE_BIT) ?
		GPIO_LINE_DIRECTION_OUT : GPIO_LINE_DIRECTION_IN;
}

static int example_gpio_direction_input(struct gpio_chip *chip, unsigned int offset)
{
	struct example_gpio *gpio = gpiochip_get_data(chip);
	unsigned long flags;

	raw_spin_lock_irqsave(&gpio->lock, flags);
	example_gpio_update_bit(gpio, EXAMPLE_DIR, false);
	raw_spin_unlock_irqrestore(&gpio->lock, flags);
	return 0;
}

static int example_gpio_direction_output(struct gpio_chip *chip, unsigned int offset,
				   int value)
{
	struct example_gpio *gpio = gpiochip_get_data(chip);
	unsigned long flags;

	raw_spin_lock_irqsave(&gpio->lock, flags);
	/* Preload the latch before enabling output to reduce glitches. */
	example_gpio_update_bit(gpio, EXAMPLE_OUT, value);
	example_gpio_update_bit(gpio, EXAMPLE_DIR, true);
	raw_spin_unlock_irqrestore(&gpio->lock, flags);
	return 0;
}

static int example_gpio_get(struct gpio_chip *chip, unsigned int offset)
{
	struct example_gpio *gpio = gpiochip_get_data(chip);

	return !!(readl(gpio->base + EXAMPLE_IN) & EXAMPLE_BIT);
}

static void example_gpio_set(struct gpio_chip *chip, unsigned int offset, int value)
{
	struct example_gpio *gpio = gpiochip_get_data(chip);
	unsigned long flags;

	raw_spin_lock_irqsave(&gpio->lock, flags);
	example_gpio_update_bit(gpio, EXAMPLE_OUT, value);
	raw_spin_unlock_irqrestore(&gpio->lock, flags);
}

static int example_gpio_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct example_gpio *gpio;
	struct resource *res;

	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!res || resource_size(res) < EXAMPLE_REG_SIZE)
		return dev_err_probe(dev, -EINVAL, "missing or too-small MMIO resource\n");

	gpio = devm_kzalloc(dev, sizeof(*gpio), GFP_KERNEL);
	if (!gpio)
		return -ENOMEM;

	gpio->base = devm_ioremap_resource(dev, res);
	if (IS_ERR(gpio->base))
		return PTR_ERR(gpio->base);

	raw_spin_lock_init(&gpio->lock);
	gpio->chip.label = dev_name(dev);
	gpio->chip.parent = dev;
	gpio->chip.owner = THIS_MODULE;
	gpio->chip.base = -1;
	gpio->chip.ngpio = 1;
	gpio->chip.can_sleep = false;
	gpio->chip.get_direction = example_gpio_get_direction;
	gpio->chip.direction_input = example_gpio_direction_input;
	gpio->chip.direction_output = example_gpio_direction_output;
	gpio->chip.get = example_gpio_get;
	gpio->chip.set = example_gpio_set;

	return devm_gpiochip_add_data(dev, &gpio->chip, gpio);
}

static const struct of_device_id example_gpio_of_match[] = {
	{ .compatible = "example,fictional-mmio-gpio" },
	/* Retain compatibility with the original one-pin example. */
	{ .compatible = "example,fictional-syspio-gpio" },
	{ }
};
MODULE_DEVICE_TABLE(of, example_gpio_of_match);

static struct platform_driver example_gpio_driver = {
	.probe = example_gpio_probe,
	.driver = {
		.name = "mmio-gpio-example",
		.of_match_table = example_gpio_of_match,
	},
};
module_platform_driver(example_gpio_driver);

MODULE_DESCRIPTION("Fictional reusable one-line MMIO GPIO example");
MODULE_LICENSE("GPL");
