"""ZL1-only WCD9335 experiment for a dedicated probe kernel source tree."""
from trace import codec, insert


def patch(src):
    src = insert(src, "struct wcd9335_codec {", """#include <linux/workqueue.h>
struct wcd9335_codec {
	struct delayed_work zl1_release;""")
    anchor = "static int wcd9335_codec_enable_dec("
    src = insert(src, anchor, r"""/* Isolated ZL1: DEC6 -> ADC1. No DAPM locks in this worker. */
static void zl1_release_hold(struct work_struct *work)
{
	struct wcd9335_codec *wcd = container_of(to_delayed_work(work),
						  struct wcd9335_codec, zl1_release);
	unsigned int mux, power, hold;
	int rc;

	rc = regmap_read(wcd->regmap, WCD9335_CDC_TX_INP_MUX_ADC_MUX6_CFG0, &mux);
	if (!rc)
		rc = regmap_read(wcd->regmap, WCD9335_ANA_AMIC1, &power);
	if (!rc && ((mux & 0xc7) != 0x41 || !(power & BIT(7))))
		rc = -ENODEV;
	if (!rc)
		rc = regmap_update_bits(wcd->regmap, WCD9335_ANA_AMIC2, BIT(6), 0);
	if (!rc)
		rc = regmap_read(wcd->regmap, WCD9335_ANA_AMIC2, &hold);
	if (!rc && (hold & BIT(6)))
		rc = -EIO;
	pr_info("zl1path stage=7 rc=%d\n", rc);
}

""" + anchor)
    src = insert(src, "wcd->component = component;", """wcd->component = component;
	INIT_DELAYED_WORK(&wcd->zl1_release, zl1_release_hold);""")
    src = insert(src, "wcd_clsh_ctrl_free(wcd->clsh_ctrl);\n\twcd9335_teardown_irqs(wcd);",
                 """cancel_delayed_work_sync(&wcd->zl1_release);
	wcd_clsh_ctrl_free(wcd->clsh_ctrl);
	wcd9335_teardown_irqs(wcd);""")
    anchor = "tx_vol_ctl_reg = WCD9335_CDC_TX0_TX_PATH_CTL + 16 * decimator;"
    return insert(src, anchor, """if (decimator == 6) {
		struct wcd9335_codec *chip = dev_get_drvdata(comp->dev);

		if (event == SND_SOC_DAPM_PRE_PMD || event == SND_SOC_DAPM_PRE_PMU)
			cancel_delayed_work_sync(&chip->zl1_release);
		if (event == SND_SOC_DAPM_POST_PMU &&
		    wcd9335_codec_find_amic_input(comp, 6) == 1)
			mod_delayed_work(system_wq, &chip->zl1_release, msecs_to_jiffies(300));
	}

	""" + anchor)


if __name__ == "__main__":
    result = patch(codec.read_text())
    if patch(result) != result:
        raise ValueError("Non-idempotent patch")
    tmp = codec.with_suffix(".hold.tmp")
    tmp.write_text(result)
    tmp.replace(codec)
