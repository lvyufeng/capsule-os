"""Instrument Q6ASM capture completions in the isolated 6.18 probe tree."""
from pathlib import Path
from trace import insert


def transport(src):
    src = insert(src, "struct audio_port_data {", """struct audio_port_data {
	u32 zl_count, zl_error, zl_empty, zl_partial, zl_offset, zl_bad, zl_status;""")
    anchor = "case ASM_DATA_EVENT_READ_DONE_V2:"
    start = src.index(anchor)
    end = src.index("case ASM_DATA_EVENT_RENDERED_EOS:", start)
    block = src[start:end]
    marker = "			phys = port->buf[hdr->token].phys;"
    block = insert(block, marker, r"""			port->zl_count++;
			if (hdr->token >= port->num_periods || !done ||
			    data->payload_size < 24) {
				port->zl_bad++;
				spin_unlock_irqrestore(&ac->lock, flags);
				ret = -EINVAL;
				goto done;
			}
			{
				const u8 *p = data->payload;
				u32 size = get_unaligned_le32(p + 16);
				u32 off = get_unaligned_le32(p + 20);
				u32 limit = port->buf[hdr->token].size;

				if (done->status) {
					port->zl_error++;
					port->zl_status = done->status;
				}
				if (!size)
					port->zl_empty++;
				else if (size != limit)
					port->zl_partial++;
				if (off)
					port->zl_offset++;
				if (off > limit || size > limit - off)
					port->zl_bad++;
			}
""" + marker)
    src = src[:start] + block + src[end:]
    marker = "	a->session[ac->session] = NULL;"
    src = insert(src, marker, r"""	{
		struct audio_port_data *p = &ac->port[SNDRV_PCM_STREAM_CAPTURE];

		if (p->zl_count)
			pr_info("zl1asm n=%u err=%u zero=%u short=%u off=%u bad=%u status=%u\n",
				p->zl_count, p->zl_error, p->zl_empty, p->zl_partial,
				p->zl_offset, p->zl_bad, p->zl_status);
	}
""" + marker)
    return insert(src, "#include <linux/module.h>",
                  "#include <linux/module.h>\n#include <linux/unaligned.h>")


def pcm(src):
    src = insert(src, "struct q6asm_dai_rtd {", """struct q6asm_dai_rtd {
	unsigned int zl_checked, zl_signal;""")
    marker = "	case ASM_CLIENT_EVENT_DATA_READ_DONE:\n		prtd->pcm_irq_pos += prtd->pcm_count;"
    src = insert(src, marker, """	case ASM_CLIENT_EVENT_DATA_READ_DONE:
		if (prtd->pcm_count && token < prtd->periods &&
		    token < substream->dma_buffer.bytes / prtd->pcm_count &&
		    substream->dma_buffer.area) {
			u8 *area = substream->dma_buffer.area;

			dma_rmb();
			prtd->zl_checked++;
			if (memchr_inv(area + (size_t)token * prtd->pcm_count,
				       0, prtd->pcm_count))
				prtd->zl_signal++;
		}
		prtd->pcm_irq_pos += prtd->pcm_count;""")
    marker = "	q6routing_stream_close(soc_prtd->dai_link->id,\n						substream->stream);\n	kfree(prtd);"
    return insert(src, marker, r"""	if (substream->stream == SNDRV_PCM_STREAM_CAPTURE)
		pr_info("zl1dma checked=%u signal=%u\n", prtd->zl_checked, prtd->zl_signal);
""" + marker)


if __name__ == "__main__":
    root = Path("src/sound/soc/qcom/qdsp6")
    changes = {}
    for name, transform in [("q6asm.c", transport), ("q6asm-dai.c", pcm)]:
        path = root / name
        changes[path] = transform(path.read_text())
        if transform(changes[path]) != changes[path]:
            raise ValueError(name)
    for path, source in changes.items():
        tmp = path.with_suffix(".diag.tmp")
        tmp.write_text(source)
        tmp.replace(path)
