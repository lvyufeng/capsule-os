"""Read hardware (not regcache) after the ZL1 TX hold workaround."""
from trace import codec, insert


def snapshot(src):
    anchor = r'pr_info("zl1path stage=7 rc=%d\n", rc);'
    return insert(src, anchor, anchor + r"""
	{
		static const struct { unsigned int reg, mask, want; } checks[] = {
			{ WCD9335_ANA_MICB1, 0xc0, 0x40 },
			{ WCD9335_ANA_AMIC1, 0x80, 0x80 },
			{ WCD9335_ANA_AMIC2, 0x40, 0x00 },
			{ WCD9335_CDC_TX_INP_MUX_ADC_MUX6_CFG0, 0xc7, 0x41 },
			{ WCD9335_CDC_TX6_TX_PATH_CTL, 0x30, 0x20 },
			{ WCD9335_CDC_IF_ROUTER_TX_MUX_CFG1, 0x30, 0x20 },
		};
		unsigned int i, val, faults = 0;

		for (i = 0; i < ARRAY_SIZE(checks); i++) {
			if (regmap_read_bypassed(wcd->regmap, checks[i].reg, &val))
				faults |= BIT(i + 6);
			else if ((val & checks[i].mask) != checks[i].want)
				faults |= BIT(i);
		}
		pr_info("zl1path stage=0 rc=%d\n", -(int)faults);
	}""")


if __name__ == "__main__":
    result = snapshot(codec.read_text())
    if snapshot(result) != result:
        raise ValueError("Non-idempotent register probe")
    tmp = codec.with_suffix(".snapshot.tmp")
    tmp.write_text(result)
    tmp.replace(codec)
