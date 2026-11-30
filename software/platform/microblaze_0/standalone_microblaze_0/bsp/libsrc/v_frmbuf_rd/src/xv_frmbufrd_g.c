#include "xv_frmbufrd.h"

XV_frmbufrd_Config XV_frmbufrd_ConfigTable[] __attribute__ ((section (".drvcfg_sec"))) = {

	{
		"xlnx,v-frmbuf-rd-2.5", /* compatible */
		0x44a00000, /* reg */
		0x1, /* xlnx,samples-per-clock */
		0x280, /* xlnx,max-cols */
		0x1e0, /* xlnx,max-rows */
		0x8, /* xlnx,max-data-width */
		0x40, /* xlnx,aximm-data-width */
		0x20, /* xlnx,aximm-addr-width */
		0x0, /* xlnx,has-rgbx8 */
		0x0, /* xlnx,has-yuvx8 */
		0x0, /* xlnx,has-yuyv8 */
		0x0, /* xlnx,has-rgba8 */
		0x0, /* xlnx,has-yuva8 */
		0x0, /* xlnx,has-rgbx10 */
		0x0, /* xlnx,has-yuvx10 */
		0x0, /* xlnx,has-y-uv8 */
		0x0, /* xlnx,has-y-uv8-420 */
		0x1, /* xlnx,has-rgb8 */
		0x0, /* xlnx,has-yuv8 */
		0x0, /* xlnx,has-y-uv10 */
		0x0, /* xlnx,has-y-uv10-420 */
		0x0, /* xlnx,has-y8 */
		0x0, /* xlnx,has-y10 */
		0x0, /* xlnx,has-bgra8 */
		0x0, /* xlnx,has-bgrx8 */
		0x0, /* xlnx,has-uyvy8 */
		0x0, /* xlnx,has-bgr8 */
		0x0, /* xlnx,has-rgbx12 */
		0x0, /* xlnx,has-rgb16 */
		0x0, /* xlnx,has-yuvx12 */
		0x0, /* xlnx,has-y-uv12 */
		0x0, /* xlnx,has-y-uv12-420 */
		0x0, /* xlnx,has-y12 */
		0x0, /* xlnx,has-yuv16 */
		0x0, /* xlnx,has-y-uv16 */
		0x0, /* xlnx,has-y-uv16-420 */
		0x0, /* xlnx,has-y16 */
		0x0, /* xlnx,has-y-u-v8 */
		0x0, /* xlnx,has-y-u-v10 */
		0x0, /* xlnx,has-y-u-v8-420 */
		0x0, /* xlnx,has-interlaced */
		0xffff, /* interrupts */
		0xffff /* interrupt-parent */
	},
	 {
		 NULL
	}
};