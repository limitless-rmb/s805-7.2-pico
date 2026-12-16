#!/usr/bin/env python3
# Imprime endereco fisico (dma) de cada buffer CAPTURE do amv4l2w no dmesg.
import shutil, time
p = '/root/k72/amports-s805/compat/vw_v4l2.c'
s = open(p).read()
if 'vw_buf_init' in s:
    print('ja patcheado')
else:
    shutil.copy(p, p + '.bak-' + time.strftime('%Y%m%d-%H%M%S'))
    old = '''static const struct vb2_ops vw_qops = {
	.queue_setup = vw_queue_setup,
	.buf_queue = vw_buf_queue,
	.start_streaming = vw_start,
	.stop_streaming = vw_stop,
};'''
    new = '''static int vw_buf_init(struct vb2_buffer *vb)
{
	if (V4L2_TYPE_IS_CAPTURE(vb->vb2_queue->type))
		pr_info(VW_NOME ": buf%u dma=0x%llx size=%lu\\n", vb->index,
			(unsigned long long)vb2_dma_contig_plane_dma_addr(vb, 0),
			vb2_plane_size(vb, 0));
	return 0;
}

static const struct vb2_ops vw_qops = {
	.queue_setup = vw_queue_setup,
	.buf_queue = vw_buf_queue,
	.buf_init = vw_buf_init,
	.start_streaming = vw_start,
	.stop_streaming = vw_stop,
};'''
    assert old in s
    s = s.replace(old, new, 1)
    open(p, 'w').write(s)
    print('PATCH2-OK')
