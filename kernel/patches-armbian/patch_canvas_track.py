import shutil, time
p = '/root/k72/amports-s805/vendor/drivers/amlogic/display/ge2d/ge2d_main.c'
s = open(p).read()
if 'ge2d_ctrack' in s:
    print('already patched')
    raise SystemExit(0)
ts = time.strftime('%Y%m%d-%H%M%S')
shutil.copy(p, p + '.bak-' + ts)

# 1) insert tracking helpers after the GE2D_CANVAS_FREE define
anchor = '#define GE2D_CANVAS_FREE\t0x46f1\n'
assert anchor in s, 'anchor missing'
helpers = anchor + r'''

/* vw: lembrar quem alocou cada canvas (GE2D_CANVAS_ALLOC) e liberar no close
 * do /dev/ge2d -- se o processo morre com SIGKILL os canvas vazavam e o pool
 * (256) esgotava depois de ~17 reinicios -> "FAIL cv Y 0".
 */
#define GE2D_CTRACK_MAX 256
struct ge2d_ctrack_s {
	struct file *owner;
	unsigned int idx;
};
static struct ge2d_ctrack_s ge2d_ctrack[GE2D_CTRACK_MAX];
static DEFINE_MUTEX(ge2d_ctrack_lock);

static void ge2d_ctrack_add(struct file *f, unsigned int idx)
{
	int i;
	mutex_lock(&ge2d_ctrack_lock);
	for (i = 0; i < GE2D_CTRACK_MAX; i++)
		if (!ge2d_ctrack[i].owner) {
			ge2d_ctrack[i].owner = f;
			ge2d_ctrack[i].idx = idx;
			break;
		}
	mutex_unlock(&ge2d_ctrack_lock);
}

static void ge2d_ctrack_del(unsigned int idx)
{
	int i;
	mutex_lock(&ge2d_ctrack_lock);
	for (i = 0; i < GE2D_CTRACK_MAX; i++)
		if (ge2d_ctrack[i].owner && ge2d_ctrack[i].idx == idx) {
			ge2d_ctrack[i].owner = NULL;
			break;
		}
	mutex_unlock(&ge2d_ctrack_lock);
}

static void ge2d_ctrack_release(struct file *f)
{
	unsigned int out[GE2D_CTRACK_MAX];
	int i, n = 0;
	mutex_lock(&ge2d_ctrack_lock);
	for (i = 0; i < GE2D_CTRACK_MAX; i++)
		if (ge2d_ctrack[i].owner == f) {
			out[n++] = ge2d_ctrack[i].idx;
			ge2d_ctrack[i].owner = NULL;
		}
	mutex_unlock(&ge2d_ctrack_lock);
	for (i = 0; i < n; i++)
		vw_ge2d_canvas_free(out[i]);
	if (n)
		amlog_level(LOG_LEVEL_LOW, "ge2d: freed %d leaked canvas on release\n", n);
}
'''
s = s.replace(anchor, helpers, 1)

# 2) track on alloc
old_alloc = '''			ret = vw_ge2d_canvas_alloc(ca.addr, ca.w, ca.h, &ca.index);
			if (!ret && copy_to_user(argp, &ca, sizeof(ca)))
				ret = -EFAULT;'''
new_alloc = '''			ret = vw_ge2d_canvas_alloc(ca.addr, ca.w, ca.h, &ca.index);
			if (!ret) {
				ge2d_ctrack_add(filp, ca.index);
				if (copy_to_user(argp, &ca, sizeof(ca)))
					ret = -EFAULT;
			}'''
assert old_alloc in s, 'alloc anchor missing'
s = s.replace(old_alloc, new_alloc, 1)

# 3) untrack on free
old_free = '''			ret = vw_ge2d_canvas_free(idx);
			break;'''
new_free = '''			ret = vw_ge2d_canvas_free(idx);
			if (!ret)
				ge2d_ctrack_del(idx);
			break;'''
assert old_free in s, 'free anchor missing'
s = s.replace(old_free, new_free, 1)

# 4) release leftover canvases on close
old_rel = '''ge2d_release(struct inode *inode, struct file *file)
{
	ge2d_context_t *context=(ge2d_context_t *)file->private_data;
'''
new_rel = '''ge2d_release(struct inode *inode, struct file *file)
{
	ge2d_context_t *context=(ge2d_context_t *)file->private_data;

	ge2d_ctrack_release(file);
'''
assert old_rel in s, 'release anchor missing'
s = s.replace(old_rel, new_rel, 1)

open(p, 'w').write(s)
print('patched ge2d_main.c (bak %s)' % ts)
