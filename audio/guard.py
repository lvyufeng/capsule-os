"""Apply only to the isolated ZL1 microphone probe kernel before building."""
from pathlib import Path

path = Path("src/sound/soc/qcom/qdsp6/q6asm-dai.c")
source = path.read_text()
anchor = "\tprtd = kzalloc(sizeof(struct q6asm_dai_rtd), GFP_KERNEL);"
guard = """	/* Capsule ZL1: require translated LPASS SID 1 before DSP access. */
	if (substream->stream == SNDRV_PCM_STREAM_CAPTURE) {
		struct iommu_domain *domain = iommu_get_domain_for_dev(dev);
		struct snd_dma_buffer *buf = &substream->dma_buffer;
		size_t offset;

		if (!domain || domain->type != IOMMU_DOMAIN_DMA ||
		    pdata->sid != 1 || !buf->bytes || !buf->area ||
		    buf->addr > U32_MAX || buf->bytes - 1 > U32_MAX - buf->addr ||
		    !IS_ALIGNED(buf->addr, PAGE_SIZE))
			return -ENODEV;
		for (offset = 0; offset < buf->bytes; offset += PAGE_SIZE)
			if (!iommu_iova_to_phys(domain, buf->addr + offset))
				return -EFAULT;
	}

"""
if guard not in source:
    marker = "#include <linux/init.h>"
    start = source.index("stream_id = cpu_dai->driver->id;")
    pos = source.index(anchor, start)
    if pos - start > 500 or source.count(marker) != 1:
        raise SystemExit("Unexpected Q6ASM source")
    source = (source[:pos] + guard + source[pos:]).replace(
        marker, marker + "\n#include <linux/iommu.h>")
    tmp = path.with_suffix(".capsule.tmp")
    tmp.write_text(source)
    tmp.replace(path)

# The temporary board has exactly one backend with one TX slot (TX6).
machine = Path("src/sound/soc/qcom/apq8096.c")
code = machine.read_text()
stereo = "channels->min = channels->max = 2;"
mono = """/* ZL1 capture-only board has one SLIMbus TX slot. */
	if (!strcmp(rtd->card->name, "Capsule ZL1") &&
	    !strcmp(rtd->dai_link->name, "SLIM Capture"))
		channels->min = channels->max = 1;
	else
		channels->min = channels->max = 2;"""
if mono not in code:
    if code.count(stereo) != 1:
        raise SystemExit("Unexpected APQ8096 fixup")
    tmp = machine.with_suffix(".capsule.tmp")
    tmp.write_text(code.replace(stereo, mono))
    tmp.replace(machine)
