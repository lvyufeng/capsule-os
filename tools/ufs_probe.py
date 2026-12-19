"""Generate isolated UFS geometry probe inputs from the phase11 SMP build."""
from pathlib import Path


def swap(text, key, value):
    if text.count(key) != 1:
        raise ValueError(key)
    return text.replace(key, value)


def board(src):
    rails = ""
    for name, uv in [('s4', 1800000), ('l20', 2950000), ('l25', 1200000), ('l28', 925000)]:
        rails += f"""
        zl1_{name}: {name} {{
            regulator-name = "zl1_{name}";
            regulator-min-microvolt = <{uv}>;
            regulator-max-microvolt = <{uv}>;
            regulator-allow-set-load;
        }};
"""
    anchor = 'compatible = "qcom,rpm-pm8994-regulators";'
    return swap(src, anchor, anchor + rails) + """
&ufsphy {
    vdda-phy-supply = <&zl1_l28>;
    vdda-pll-supply = <&vreg_l12a_1p8>;
    status = "okay";
};
&ufshc {
    vcc-supply = <&zl1_l20>;
    vccq-supply = <&zl1_l25>;
    vccq2-supply = <&zl1_s4>;
    vcc-max-microamp = <600000>;
    vccq-max-microamp = <450000>;
    vccq2-max-microamp = <450000>;
    status = "okay";
};
"""


def init(src):
    marker = '        if (wdt_report)'
    return swap(src, marker, r'''        static unsigned long long sectors;
        if (!sectors) {
            int cap = open("/sys/bus/platform/devices/624000.ufshc/"
                           "geometry_descriptor/raw_device_capacity", O_RDONLY | O_CLOEXEC);
            if (cap >= 0) {
                char buf[32] = {0};
                ssize_t n = read(cap, buf, sizeof(buf)-1);
                close(cap);
                if (n == 19 && !memcmp(buf, "0x", 2) && buf[18] == '\n' &&
                    strspn(buf+2, "0123456789abcdefABCDEF") == 16) {
                    unsigned long long value = strtoull(buf+2, NULL, 16);
                    if (value && value <= (~0ULL >> 9))
                        sectors = value;
                }
            }
        }
        if (sectors) {
            snprintf(msg, sizeof(msg), "ZL1UFS sectors=%llu\n", sectors);
            put("/dev/ttyGS0", msg);
        } else {
            put("/dev/ttyGS0", "ZL1UFS pending\n");
        }
''' + marker)


def verify(src):
    src = swap(src, '== "disabled", "UFS enabled")',
               '== "okay" and state("/soc@0/phy@627000") == "okay", "Missing UFS")')
    src = swap(src, 'RELOCATABLE USB_DWC3_QCOM',
               'BLOCK SCSI SCSI_UFSHCD SCSI_UFS_QCOM PHY_QCOM_QMP_UFS RELOCATABLE USB_DWC3_QCOM')
    return swap(src, 'MODULES BLOCK NET SCSI_UFSHCD MMC',
                'MODULES NET BLK_DEV_SD CHR_DEV_SG BLK_DEV_BSG SCSI_UFS_BSG MMC')


if __name__ == '__main__':
    name = 'msm8996pro-leeco-zl1-dvt1.dts'
    for path, fn in [('inputs/'+name, board), ('smp/init.c', init), ('smp/verify.py', verify)]:
        p = Path(path)
        (Path('ufs') / p.name).write_text(fn(p.read_text()))
