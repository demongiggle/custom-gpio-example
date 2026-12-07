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
#include <linux/irq.h>
#include <linux/irqchip/chained_irq.h>
#include <linux/irqdesc.h>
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

/* Extra registers of the fictional IRQ-capable variant. */
#define EXAMPLE_IRQ_ENABLE 0x0c /* bit 0 enables the parent signal */
#define EXAMPLE_IRQ_MODE   0x10 /* 0 = off, 1 = falling edge, 2 = low level */
#define EXAMPLE_IRQ_STATUS 0x14 /* masked pending; write bit 0 to clear edge */
#define EXAMPLE_IRQ_SIZE   0x18

#define EXAMPLE_IRQ_OFF     0
#define EXAMPLE_IRQ_FALLING 1
#define EXAMPLE_IRQ_LOW     2

#define EXAMPLE_IRQ_COMPAT "example,fictional-mmio-gpio-irq"

struct example_gpio {
	void __iomem *base;
	struct gpio_chip chip;
	/* Serializes RMW by this driver only; it does not protect other drivers. */
	raw_spinlock_t lock;
#ifdef CONFIG_GPIOLIB_IRQCHIP
	unsigned int parent_irq;
#endif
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

#ifdef CONFIG_GPIOLIB_IRQCHIP
static void example_gpio_irq_ack(struct irq_data *d)
{
	struct gpio_chip *chip = irq_data_get_irq_chip_data(d);
	struct example_gpio *gpio = gpiochip_get_data(chip);

	/* Only the edge latch clears. Level pending follows the input pin. */
	writel(EXAMPLE_BIT, gpio->base + EXAMPLE_IRQ_STATUS);
	readl(gpio->base + EXAMPLE_IRQ_STATUS);
}

static void example_gpio_irq_mask(struct irq_data *d)
{
	struct gpio_chip *chip = irq_data_get_irq_chip_data(d);
	struct example_gpio *gpio = gpiochip_get_data(chip);

	writel(0, gpio->base + EXAMPLE_IRQ_ENABLE);
	readl(gpio->base + EXAMPLE_IRQ_ENABLE);
	gpiochip_disable_irq(chip, irqd_to_hwirq(d));
}

static void example_gpio_irq_unmask(struct irq_data *d)
{
	struct gpio_chip *chip = irq_data_get_irq_chip_data(d);
	struct example_gpio *gpio = gpiochip_get_data(chip);

	gpiochip_enable_irq(chip, irqd_to_hwirq(d));
	writel(EXAMPLE_BIT, gpio->base + EXAMPLE_IRQ_ENABLE);
}

static int example_gpio_irq_set_type(struct irq_data *d, unsigned int type)
{
	struct gpio_chip *chip = irq_data_get_irq_chip_data(d);
	struct example_gpio *gpio = gpiochip_get_data(chip);
	irq_flow_handler_t handler;
	u32 mode;

	switch (type) {
	case IRQ_TYPE_EDGE_FALLING:
		mode = EXAMPLE_IRQ_FALLING;
		handler = handle_edge_irq;
		break;
	case IRQ_TYPE_LEVEL_LOW:
		mode = EXAMPLE_IRQ_LOW;
		handler = handle_level_irq;
		break;
	default:
		return -EINVAL;
	}

	writel(mode, gpio->base + EXAMPLE_IRQ_MODE);
	example_gpio_irq_ack(d);
	irq_set_handler_locked(d, handler);

	return 0;
}

static const struct irq_chip example_gpio_irq_chip = {
	.name = "example-mmio-gpio",
	.irq_ack = example_gpio_irq_ack,
	.irq_mask = example_gpio_irq_mask,
	.irq_unmask = example_gpio_irq_unmask,
	.irq_set_type = example_gpio_irq_set_type,
	.flags = IRQCHIP_IMMUTABLE | IRQCHIP_SET_TYPE_MASKED,
	GPIOCHIP_IRQ_RESOURCE_HELPERS,
};

static void example_gpio_parent_irq(struct irq_desc *desc)
{
	struct gpio_chip *chip = irq_desc_get_handler_data(desc);
	struct example_gpio *gpio = gpiochip_get_data(chip);
	struct irq_chip *parent = irq_desc_get_chip(desc);

	chained_irq_enter(parent, desc);
	if (readl(gpio->base + EXAMPLE_IRQ_STATUS) & EXAMPLE_BIT)
		generic_handle_domain_irq(chip->irq.domain, 0);
	chained_irq_exit(parent, desc);
}

static int example_gpio_setup_irq(struct platform_device *pdev,
				  struct example_gpio *gpio)
{
	struct gpio_irq_chip *girq = &gpio->chip.irq;
	int irq;

	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;

	/* Quiesce the hardware before gpiolib installs the parent handler. */
	writel(0, gpio->base + EXAMPLE_IRQ_ENABLE);
	writel(EXAMPLE_IRQ_OFF, gpio->base + EXAMPLE_IRQ_MODE);
	writel(EXAMPLE_BIT, gpio->base + EXAMPLE_IRQ_STATUS);
	readl(gpio->base + EXAMPLE_IRQ_STATUS);

	gpio->parent_irq = irq;
	gpio_irq_chip_set_chip(girq, &example_gpio_irq_chip);
	girq->parent_handler = example_gpio_parent_irq;
	girq->num_parents = 1;
	girq->parents = &gpio->parent_irq;
	girq->default_type = IRQ_TYPE_NONE;
	girq->handler = handle_bad_irq;

	return 0;
}
#else
static int example_gpio_setup_irq(struct platform_device *pdev,
				  struct example_gpio *gpio)
{
	return dev_err_probe(&pdev->dev, -EOPNOTSUPP,
			     "IRQ variant requires CONFIG_GPIOLIB_IRQCHIP\n");
}
#endif

static int example_gpio_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	bool has_irq = of_device_is_compatible(dev->of_node, EXAMPLE_IRQ_COMPAT);
	struct example_gpio *gpio;
	struct resource *res;
	int ret;

	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!res || resource_size(res) < (has_irq ? EXAMPLE_IRQ_SIZE : EXAMPLE_REG_SIZE))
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

	if (has_irq) {
		ret = example_gpio_setup_irq(pdev, gpio);
		if (ret)
			return ret;
	}

	return devm_gpiochip_add_data(dev, &gpio->chip, gpio);
}

static const struct of_device_id example_gpio_of_match[] = {
	{ .compatible = EXAMPLE_IRQ_COMPAT },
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
