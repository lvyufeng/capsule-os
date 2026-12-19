"""Optional phase11 diagnostic build. Emit only stage numbers and errno."""
from pathlib import Path

codec = Path("src/sound/soc/codecs/wcd9335.c")
slim = Path("src/drivers/slimbus/stream.c")


def insert(src, anchor, replacement):
    if replacement in src:
        return src
    if src.count(anchor) != 1:
        raise ValueError(f"Unexpected kernel source near {anchor!r}")
    return src.replace(anchor, replacement)


def trace_codec(src):
    for stage, call in enumerate(("slim_stream_prepare(dai_data->sruntime, cfg)",
                                  "slim_stream_enable(dai_data->sruntime)"), 1):
        src = insert(src, f"\t\t{call};", f"""		{{
			int rc = {call};

			if (substream->stream == SNDRV_PCM_STREAM_CAPTURE)
				pr_info("zl1path stage={stage} rc=%d\\n", rc);
		}}""")
    for stage, func in enumerate(("__wcd9335_codec_enable_micbias",
                                  "wcd9335_codec_enable_adc",
                                  "wcd9335_codec_enable_dec"), 4):
        start = src.index("static int " + func + "(")
        pos = src.index("switch (event) {", start)
        if pos > src.index("\n}", start):
            raise ValueError(func)
        tag = f'if (event == SND_SOC_DAPM_PRE_PMU)\n\t\tpr_info("zl1path stage={stage} rc=0\\n");\n\t'
        if tag not in src:
            src = src[:pos] + tag + src[pos:]
    return src


def trace_slim(src):
    return insert(src, "\t\tslim_connect_port_channel(rt, port);", """		{
			int rc = slim_connect_port_channel(rt, port);

			if (cfg->direction == SNDRV_PCM_STREAM_CAPTURE)
				pr_info("zl1path stage=3 rc=%d\\n", rc);
		}""")


if __name__ == "__main__":
    changes = {codec: trace_codec(codec.read_text()), slim: trace_slim(slim.read_text())}
    for path, text in changes.items():
        if path.read_text() != text:
            tmp = path.with_suffix(".trace.tmp")
            tmp.write_text(text)
            tmp.replace(path)
