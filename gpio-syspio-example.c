// SPDX-License-Identifier: GPL-2.0-only
/*
 * Fictional one-line MMIO GPIO controller for Linux 6.6.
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
#define SYSPIO_DIR        0x00 /* bit 0: 1 = output, 0 = input */
#define SYSPIO_OUT        0x04 /* bit 0: output latch */
#define SYSPIO_IN         0x08 /* bit 0: physical pad input */
#define SYSPIO_REG_SIZE   0x0c
#define SYSPIO_BIT        BIT(0)

struct syspio_gpio {
	void __iomem *base;
	struct gpio_chip chip;
	/* Serializes RMW by this driver only; it does not protect other drivers. */
	raw_spinlock_t lock;
};

static void syspio_update_bit(struct syspio_gpio *gpio, unsigned int reg,
			      bool set)
{
	u32 value = readl(gpio->base + reg);

	value = set ? value | SYSPIO_BIT : value & ~SYSPIO_BIT;
	writel(value, gpio->base + reg);
}

static int syspio_get_direction(struct gpio_chip *chip, unsigned int offset)
{
	struct syspio_gpio *gpio = gpiochip_get_data(chip);

	return (readl(gpio->base + SYSPIO_DIR) & SYSPIO_BIT) ?
		GPIO_LINE_DIRECTION_OUT : GPIO_LINE_DIRECTION_IN;
}

static int syspio_direction_input(struct gpio_chip *chip, unsigned int offset)
{
	struct syspio_gpio *gpio = gpiochip_get_data(chip);
	unsigned long flags;

	raw_spin_lock_irqsave(&gpio->lock, flags);
	syspio_update_bit(gpio, SYSPIO_DIR, false);
	raw_spin_unlock_irqrestore(&gpio->lock, flags);
	return 0;
}

static int syspio_direction_output(struct gpio_chip *chip, unsigned int offset,
				   int value)
{
	struct syspio_gpio *gpio = gpiochip_get_data(chip);
	unsigned long flags;

	raw_spin_lock_irqsave(&gpio->lock, flags);
	/* Preload the latch before enabling output to reduce glitches. */
	syspio_update_bit(gpio, SYSPIO_OUT, value);
	syspio_update_bit(gpio, SYSPIO_DIR, true);
	raw_spin_unlock_irqrestore(&gpio->lock, flags);
	return 0;
}

static int syspio_get(struct gpio_chip *chip, unsigned int offset)
{
	struct syspio_gpio *gpio = gpiochip_get_data(chip);

	return !!(readl(gpio->base + SYSPIO_IN) & SYSPIO_BIT);
}

static void syspio_set(struct gpio_chip *chip, unsigned int offset, int value)
{
	struct syspio_gpio *gpio = gpiochip_get_data(chip);
	unsigned long flags;

	raw_spin_lock_irqsave(&gpio->lock, flags);
	syspio_update_bit(gpio, SYSPIO_OUT, value);
	raw_spin_unlock_irqrestore(&gpio->lock, flags);
}

static int syspio_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct syspio_gpio *gpio;
	struct resource *res;

	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!res || resource_size(res) < SYSPIO_REG_SIZE)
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
	gpio->chip.get_direction = syspio_get_direction;
	gpio->chip.direction_input = syspio_direction_input;
	gpio->chip.direction_output = syspio_direction_output;
	gpio->chip.get = syspio_get;
	gpio->chip.set = syspio_set;

	return devm_gpiochip_add_data(dev, &gpio->chip, gpio);
}

static const struct of_device_id syspio_of_match[] = {
	{ .compatible = "example,fictional-syspio-gpio" },
	{ }
};
MODULE_DEVICE_TABLE(of, syspio_of_match);

static struct platform_driver syspio_driver = {
	.probe = syspio_probe,
	.driver = {
		.name = "syspio-gpio-example",
		.of_match_table = syspio_of_match,
	},
};
module_platform_driver(syspio_driver);

MODULE_DESCRIPTION("Fictional one-line SYSPIO GPIO example");
MODULE_LICENSE("GPL");
