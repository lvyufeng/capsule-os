"""Optional DMA overwrite check after readback.py, isolated probe tree only."""
from pathlib import Path
from trace import insert


def mark(src):
    field = "unsigned int zl_checked, zl_signal;"
    src = insert(src, field, field + "\n\tunsigned int zl_pending, zl_left;")
    queue = "\t\tfor (i = 0; i < runtime->periods; i++)\n\t\t\tq6asm_read(prtd->audio_client, prtd->stream_id);"
    src = insert(src, queue, """		if (substream->stream == SNDRV_PCM_STREAM_CAPTURE &&
		    runtime->periods == 4 && prtd->periods == 4 &&
		    prtd->pcm_count == 1920 && substream->dma_buffer.area &&
		    substream->dma_buffer.bytes >= 4 * 1920) {
			prtd->zl_pending = 15 | BIT(4); /* bit 4 records arming */
			prtd->zl_left = 0;
			for (i = 0; i < 4; i++)
				memset(substream->dma_buffer.area + i * 1920, 0x5a, 8);
			dma_wmb();
		}
""" + queue)
    src = insert(src, "			prtd->zl_checked++;", """			if (token < 4 && prtd->pcm_count == 1920 &&
			    (prtd->zl_pending & BIT(token))) {
				u8 *head = area + token * 1920;

				prtd->zl_pending &= ~BIT(token);
				if (!memchr_inv(head, 0x5a, 8))
					prtd->zl_left++;
				memset(head, 0, 8);
			}
			prtd->zl_checked++;""")
    anchor = '\tif (substream->stream == SNDRV_PCM_STREAM_CAPTURE)\n\t\tpr_info("zl1dma checked='
    return insert(src, anchor, r"""	if (substream->stream == SNDRV_PCM_STREAM_CAPTURE &&
	    (prtd->zl_pending & BIT(4)))
		pr_info("zl1dma checked=%u signal=%u\n",
			4U - (unsigned int)hweight32(prtd->zl_pending & 15), prtd->zl_left);
""" + anchor)


if __name__ == "__main__":
    path = Path("src/sound/soc/qcom/qdsp6/q6asm-dai.c")
    source = mark(path.read_text())
    if mark(source) != source:
        raise ValueError("non-idempotent DMA probe")
    tmp = path.with_suffix(".marker.tmp")
    tmp.write_text(source)
    tmp.replace(path)
