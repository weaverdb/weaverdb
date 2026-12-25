/*-------------------------------------------------------------------------
 *
 * shadow_probe.c
 *	  Internal buffer-pool probe helpers for weaver_dbwriter_cio_test.
 *
 * Kept in its own translation unit so internal backend headers do not clash
 * with the client-side WeaverInterface.h definitions in dbwriter_cio_test.c.
 *
 *-------------------------------------------------------------------------
 */

#include "weaverdb.h"
#include "storage/buf_internals.h"
#include "storage/bufmgr.h"
#include "storage/bufpage.h"

#include <string.h>

int
probe_list_buffers(const char *relname, int *buf_ids, int max_ids)
{
	int			i;
	int			count = 0;

	if (BufferDescriptors == NULL || relname == NULL || buf_ids == NULL || max_ids <= 0)
		return 0;

	for (i = 0; i < MaxBuffers && count < max_ids; i++)
	{
		BufferDesc *buf = &BufferDescriptors[i];
		bool		match = false;

		pthread_mutex_lock(&(buf->cntx_lock.guard));
		if ((buf->locflags & BM_VALID) &&
			strcmp(buf->blind.relname, relname) == 0)
		{
			match = true;
		}
		pthread_mutex_unlock(&(buf->cntx_lock.guard));

		if (match)
			buf_ids[count++] = i;
	}
	return count;
}

long
probe_copy_buffer_images(int buf_id, void *data_out, void *shadow_out)
{
	BufferDesc *buf;
	long		gen;

	if (buf_id < 0 || buf_id >= MaxBuffers || BufferDescriptors == NULL)
		return -1;

	buf = &BufferDescriptors[buf_id];
	pthread_mutex_lock(&(buf->io_in_progress_lock.guard));
	if (data_out != NULL)
		memcpy(data_out, buf->data, BLCKSZ);
	if (shadow_out != NULL)
		memcpy(shadow_out, buf->shadow, BLCKSZ);
	gen = buf->generation;
	pthread_mutex_unlock(&(buf->io_in_progress_lock.guard));

	return gen;
}

int
probe_verify_advance_shadow_crc(int buf_id, long gen)
{
	BufferDesc *buf;
	Block		blk;

	if (buf_id < 0 || buf_id >= MaxBuffers || BufferDescriptors == NULL)
		return 0;

	buf = &BufferDescriptors[buf_id];
	blk = AdvanceBufferIO(gen, buf, false);
	if (blk == NULL)
		return 0;
	return PageConfirmChecksum((Page) blk) ? 1 : 0;
}
