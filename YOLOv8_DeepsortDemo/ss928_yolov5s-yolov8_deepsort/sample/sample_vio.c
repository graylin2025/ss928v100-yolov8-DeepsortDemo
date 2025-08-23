/*
  Copyright (c), 2001-2022, Shenshu Tech. Co., Ltd.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <sys/ioctl.h>

#include "sample_comm.h"
#include "securec.h"
#include "sample_common_ive.h"
#include "uiapp.h"
#include "sample_npu_process.h"
#include "detectobjs.h"
#include "uiapp.h"
#include "wrapperDeepSort.h"

static volatile sig_atomic_t g_sig_flag = 0;
static ot_size g_vi_size; // by graylin2025.08.22

#define X_ALIGN 16
#define Y_ALIGN 2
#define out_ratio_1(x) ((x) / 3)
#define out_ratio_2(x) ((x) * 2 / 3)
#define out_ratio_3(x) ((x) / 2)
#define check_digit(x) ((x) >= '0' && (x) <= '9')

#define VB_RAW_CNT_NONE     0
#define VB_LINEAR_RAW_CNT   5
#define VB_WDR_RAW_CNT      8
#define VB_MULTI_RAW_CNT    15
#define VB_YUV_ROUTE_CNT    10
#define VB_DOUBLE_YUV_CNT   15
#define VB_MULTI_YUV_CNT    30
ot_vb_blk vb_blk;
pthread_t nnn_pid;
pthread_t vodrawrc_pid;
static int nnn_thd_run = 0;
stYolovDetectObjs* pDrawInfo;
static pthread_mutex_t algolock = PTHREAD_MUTEX_INITIALIZER;

#define FEATURE_SORT 1
#define SAMPLE_STREAM_PATH "./source_file"

static sample_vo_cfg g_vo_cfg = {
    .vo_dev = SAMPLE_VO_DEV_UHD,
    .vo_intf_type = OT_VO_INTF_HDMI,
    .intf_sync = OT_VO_OUT_1080P60,
    .bg_color = COLOR_RGB_BLACK,
    .pix_format = OT_PIXEL_FORMAT_YVU_SEMIPLANAR_420,
    .disp_rect = {0, 0, 1920, 1080},
    .image_size = {1920, 1080},
    .vo_part_mode = OT_VO_PARTITION_MODE_SINGLE,
    .dis_buf_len = 3, /* 3: def buf len for single */
    .dst_dynamic_range = OT_DYNAMIC_RANGE_SDR8,
    .vo_mode = VO_MODE_2MUX,
    .compress_mode = OT_COMPRESS_MODE_NONE,
};

static sample_comm_venc_chn_param g_venc_chn_param = {
    .frame_rate           = 30, /* 30 is a number */
    .stats_time           = 1,  /* 1 is a number */
    .gop                  = 30, /* 30 is a number */
    .venc_size            = {1920, 1080},
    .size                 = PIC_1080P,
    .profile              = 0,
    .is_rcn_ref_share_buf = TD_FALSE,
    .gop_attr             = {
        .gop_mode = OT_VENC_GOP_MODE_NORMAL_P,
        .normal_p = {2},
    },
    .type                 = OT_PT_H265,
    .rc_mode              = SAMPLE_RC_VBR,
};

static td_void sample_get_char(td_void)
{
    if (g_sig_flag == 1) {
        return;
    }
    sample_pause();
}

static td_void sample_vi_get_default_vb_config(ot_size* size, ot_vb_cfg* vb_cfg, ot_vi_video_mode video_mode,
    td_u32 yuv_cnt, td_u32 raw_cnt)
{
    ot_vb_calc_cfg calc_cfg;
    ot_pic_buf_attr buf_attr;

    (td_void)memset_s(vb_cfg, sizeof(ot_vb_cfg), 0, sizeof(ot_vb_cfg));
    vb_cfg->max_pool_cnt = 128; /* 128 blks */

    /* default YUV pool: SP420 + compress_seg */
    buf_attr.width = size->width;
    buf_attr.height = size->height;
    buf_attr.align = OT_DEFAULT_ALIGN;
    buf_attr.bit_width = OT_DATA_BIT_WIDTH_8;
    buf_attr.pixel_format = OT_PIXEL_FORMAT_YVU_SEMIPLANAR_420;
    buf_attr.compress_mode = OT_COMPRESS_MODE_SEG;
    ot_common_get_pic_buf_cfg(&buf_attr, &calc_cfg);

    vb_cfg->common_pool[0].blk_size = calc_cfg.vb_size;
    vb_cfg->common_pool[0].blk_cnt = yuv_cnt;

    /* default raw pool: raw12bpp + compress_line */
    buf_attr.pixel_format = OT_PIXEL_FORMAT_RGB_BAYER_12BPP;
    buf_attr.compress_mode = (video_mode == OT_VI_VIDEO_MODE_NORM ? OT_COMPRESS_MODE_LINE : OT_COMPRESS_MODE_NONE);
    ot_common_get_pic_buf_cfg(&buf_attr, &calc_cfg);
    vb_cfg->common_pool[1].blk_size = calc_cfg.vb_size;
    vb_cfg->common_pool[1].blk_cnt = raw_cnt;
}

static td_s32 sample_vio_sys_init(ot_vi_vpss_mode_type mode_type, ot_vi_video_mode video_mode,
    td_u32 yuv_cnt, td_u32 raw_cnt)
{
    td_s32 ret;
    ot_size size;
    ot_vb_cfg vb_cfg;
    td_u32 supplement_config;
    sample_sns_type sns_type = SENSOR0_TYPE;

    sample_comm_vi_get_size_by_sns_type(sns_type, &size);
    sample_vi_get_default_vb_config(&size, &vb_cfg, video_mode, yuv_cnt, raw_cnt);

    supplement_config = OT_VB_SUPPLEMENT_BNR_MOT_MASK;
    ret = sample_comm_sys_init_with_vb_supplement(&vb_cfg, supplement_config);
    if (ret != TD_SUCCESS) {
        return TD_FAILURE;
    }

    ret = sample_comm_vi_set_vi_vpss_mode(mode_type, video_mode);
    if (ret != TD_SUCCESS) {
        return TD_FAILURE;
    }

    return TD_SUCCESS;
}

static td_s32 sample_vio_start_vpss(ot_vpss_grp grp, ot_size* in_size)
{
    td_s32 ret;
    ot_vpss_grp_attr grp_attr;
    ot_vpss_chn_attr chn_attr;
    td_bool chn_enable[OT_VPSS_MAX_PHYS_CHN_NUM] = { TD_TRUE, TD_TRUE, TD_FALSE, TD_FALSE };

    sample_comm_vpss_get_default_grp_attr(&grp_attr);
    grp_attr.max_width = in_size->width;
    grp_attr.max_height = in_size->height;
    sample_comm_vpss_get_default_chn_attr(&chn_attr);
    chn_attr.width = in_size->width;
    chn_attr.height = in_size->height;

    ot_vpss_chn_attr chn_attrex[2];
    // VPSS 通道0: 专门用于显示，输出1080p			//by graylin2025.08.22
    memcpy(&chn_attrex[0], &chn_attr, sizeof(chn_attr));
    chn_attrex[0].width = 1920;
    chn_attrex[0].height = 1080;
    chn_attrex[0].depth = 3;

    // VPSS 通道1: 专门用于编码和NPU，输出原始尺寸
	memcpy(&chn_attrex[1], &chn_attr, sizeof(chn_attr));
	// chn_attrex[1].width = in_size->width; // 这是错误的代码
	// chn_attrex[1].height = in_size->height; // 这是错误的代码
	chn_attrex[1].width = 640; // 这是修正后的代码，让VPSS输出640x640
	chn_attrex[1].height = 640; // 这是修正后的代码，让VPSS输出640x640
	chn_attrex[1].compress_mode = OT_COMPRESS_MODE_NONE;
	chn_attrex[1].depth = 1;

    chn_attrex[0].depth = 3;		//by graylin2025.08.22
    ret = sample_common_vpss_start(grp, chn_enable, &grp_attr, chn_attrex, OT_VPSS_MAX_PHYS_CHN_NUM);
    // ...
    if (ret != TD_SUCCESS) {
        return ret;
    }
    return TD_SUCCESS;
}

static td_void sample_vio_stop_vpss(ot_vpss_grp grp)
{
    td_bool chn_enable[OT_VPSS_MAX_PHYS_CHN_NUM] = { TD_TRUE, TD_FALSE, TD_FALSE, TD_FALSE };

    sample_common_vpss_stop(grp, chn_enable, OT_VPSS_MAX_PHYS_CHN_NUM);
}

static td_s32 sample_vio_start_vo(sample_vo_mode vo_mode)
{
    g_vo_cfg.vo_mode = vo_mode;

    return sample_comm_vo_start_vo(&g_vo_cfg);
}

static td_void sample_vio_stop_vo(td_void)
{
    sample_comm_vo_stop_vo(&g_vo_cfg);
}

static td_s32 sample_vio_start_venc(ot_venc_chn venc_chn[], td_u32 chn_num, const ot_size *in_size)
{
    td_s32 i, ret;

    g_venc_chn_param.venc_size.width  = in_size->width;
    g_venc_chn_param.venc_size.height = in_size->height;
    g_venc_chn_param.size = sample_comm_sys_get_pic_enum(in_size);

    for (i = 0; i < (td_s32)chn_num; i++) {
        ret = sample_comm_venc_start(venc_chn[i], &g_venc_chn_param);
        if (ret != TD_SUCCESS) {
            goto exit;
        }
    }

    ret = sample_comm_venc_start_get_stream(venc_chn, chn_num);
    if (ret != TD_SUCCESS) {
        goto exit;
    }

    return TD_SUCCESS;

exit:
    for (i = i - 1; i >= 0; i--) {
        sample_comm_venc_stop(venc_chn[i]);
    }
    return TD_FAILURE;
}

static td_void sample_vio_stop_venc(ot_venc_chn venc_chn[], td_u32 chn_num)
{
    td_u32 i;

    sample_comm_venc_stop_get_stream(chn_num);

    for (i = 0; i < chn_num; i++) {
        sample_comm_venc_stop(venc_chn[i]);
    }
}

static td_s32 sample_vio_start_venc_and_vo(ot_vpss_grp vpss_grp[], td_u32 grp_num, const ot_size *in_size)
{
    td_u32 i;
    td_s32 ret;
    sample_vo_mode vo_mode = VO_MODE_1MUX;
    // const ot_vpss_chn vpss_chn = 0; // 这是错误的代码
    const ot_vpss_chn vpss_chn_for_vo = 0; // 用于显示的通道
    const ot_vpss_chn vpss_chn_for_venc = 1; // 用于编码的通道		by graylin2025.08.22
    ot_vo_chn vo_chn[4] = {0, 1, 2, 3};     /* 4: max chn num, 0/1/2/3 chn id */
    ot_venc_chn venc_chn[4] = {0, 1, 2, 3}; /* 4: max chn num, 0/1/2/3 chn id */

    if (grp_num > 1) {
        vo_mode = VO_MODE_4MUX;
    }

    ret = sample_vio_start_vo(vo_mode);
    if (ret != TD_SUCCESS) {
        goto start_vo_failed;
    }

    ret = sample_vio_start_venc(venc_chn, grp_num, in_size);
    if (ret != TD_SUCCESS) {
        goto start_venc_failed;
    }

    for (i = 0; i < grp_num; i++) {
        //sample_comm_vpss_bind_vo(vpss_grp[i], vpss_chn, vo_layer, vo_chn[i]);		//by graylin2025.0822
        // sample_comm_vpss_bind_venc(vpss_grp[i], vpss_chn, venc_chn[i]); // 这是错误的代码
        sample_comm_vpss_bind_venc(vpss_grp[i], vpss_chn_for_venc, venc_chn[i]); // 这是修正后的代码
    }
    return TD_SUCCESS;

start_venc_failed:
    sample_vio_stop_vo();
start_vo_failed:
    return TD_FAILURE;
}

static td_void sample_vio_stop_venc_and_vo(ot_vpss_grp vpss_grp[], td_u32 grp_num)
{
    td_u32 i;
    const ot_vpss_chn vpss_chn = 0;
    const ot_vo_layer vo_layer = 0;
    ot_vo_chn vo_chn[4] = {0, 1, 2, 3};     /* 4: max chn num, 0/1/2/3 chn id */
    ot_venc_chn venc_chn[4] = {0, 1, 2, 3}; /* 4: max chn num, 0/1/2/3 chn id */

    for (i = 0; i < grp_num; i++) {
        //sample_comm_vpss_un_bind_vo(vpss_grp[i], vpss_chn, vo_layer, vo_chn[i]);			by graylin2025.08.22
        sample_comm_vpss_un_bind_venc(vpss_grp[i], vpss_chn, venc_chn[i]);
    }

    sample_vio_stop_venc(venc_chn, grp_num);
    sample_vio_stop_vo();
}


long getms()
{
    struct timeval start;
    gettimeofday(&start, NULL);
    long ms = (start.tv_sec) * 1000 + (start.tv_usec) / 1000;
    return ms;
}

int vgsdraw(ot_video_frame_info* pframe, stYolovDetectObjs* pOut) {
    td_s32 ret;
    if (!pOut && pOut->id_count <= 0) {
        return -1;
    }
    ot_vgs_handle h_handle = -1;
    ot_vgs_task_attr vgs_task_attr = { 0 };
    static ot_vgs_line stLines[OBJDETECTMAX];
    int thick = 2;
    int color = 0x00FF00;
    int colors[7] = { 0x0000ff,0x00FF00,0xff0000,0x00FFff,0xffFF00,0x000000,0xffffff };

    int linecount = 0;
    for (int i = 0; i < pOut->id_count; i++) {
        int xs = pOut->id_objs[i].x & 0xFFFE;
        int ys = pOut->id_objs[i].y & 0xFFFE;
        int xe = (pOut->id_objs[i].x + pOut->id_objs[i].w) & 0xFFFE;
        int ye = (pOut->id_objs[i].y + pOut->id_objs[i].h) & 0xFFFE;
        if (pOut->id_objs[i].w < 0 || pOut->id_objs[i].w > pframe->video_frame.width) {
            continue;
        }
        if (pOut->id_objs[i].h < 0 || pOut->id_objs[i].h >  pframe->video_frame.height) {
            continue;
        }
        color = colors[pOut->id_objs[i].id % 7];
        // 上方的线条
        stLines[linecount].color = color;
        stLines[linecount].thick = thick;
        stLines[linecount].start_point.x = xs;
        stLines[linecount].start_point.y = ys;
        stLines[linecount].end_point.x = xe;
        stLines[linecount].end_point.y = ys;
        linecount++;

        // 左边的线条
        stLines[linecount].color = color;
        stLines[linecount].thick = thick;
        stLines[linecount].start_point.x = xs;
        stLines[linecount].start_point.y = ys;
        stLines[linecount].end_point.x = xs;
        stLines[linecount].end_point.y = ye;
        linecount++;

        // 右边线条
        stLines[linecount].color = color;
        stLines[linecount].thick = thick;
        stLines[linecount].start_point.x = xe;
        stLines[linecount].start_point.y = ys;
        stLines[linecount].end_point.x = xe;
        stLines[linecount].end_point.y = ye;
        linecount++;

        // 下边线条
        stLines[linecount].color = color;
        stLines[linecount].thick = thick;
        stLines[linecount].start_point.x = xs;
        stLines[linecount].start_point.y = ye;
        stLines[linecount].end_point.x = xe;
        stLines[linecount].end_point.y = ye;
        linecount++;
    }

    if (linecount <= 0) {
        return -1;
    }
    // printf("linecount:%d\n",linecount);
    ret = ss_mpi_vgs_begin_job(&h_handle);
    if (ret != TD_SUCCESS) {
        return TD_FAILURE;
    }
    if (memcpy_s(&vgs_task_attr.img_in, sizeof(ot_video_frame_info), pframe,
        sizeof(ot_video_frame_info)) != EOK) {
        return TD_FAILURE;
    }
    if (memcpy_s(&vgs_task_attr.img_out, sizeof(ot_video_frame_info), pframe,
        sizeof(ot_video_frame_info)) != EOK) {
        return TD_FAILURE;
    }

    ret = ss_mpi_vgs_add_draw_line_task(h_handle, &vgs_task_attr, stLines,
        linecount);
    if (ret != TD_SUCCESS) {
        ss_mpi_vgs_cancel_job(h_handle);
        printf("ss_mpi_vgs_add_draw_line_task ret:%08X\n", ret);
        return TD_FAILURE;
    }

    /* step5: start VGS work */
    ret = ss_mpi_vgs_end_job(h_handle);
    if (ret != TD_SUCCESS) {
        ss_mpi_vgs_cancel_job(h_handle);
        return TD_FAILURE;
    }

    return ret;
}

static td_s32 framecpy(ot_svp_dst_img* dstf,
    ot_video_frame_info* srcf) {
    td_s32 ret = OT_ERR_IVE_NULL_PTR;
    ot_ive_handle handle;
    ot_svp_src_data src_data;
    ot_svp_dst_data dst_data;
    ot_ive_dma_ctrl ctrl = { OT_IVE_DMA_MODE_DIRECT_COPY, 0, 0, 0, 0 };
    td_bool is_finish = TD_FALSE;
    td_bool is_block = TD_TRUE;
    // Copy Y
    int w = dstf->width;
    int h = dstf->height;
    src_data.phys_addr = srcf->video_frame.phys_addr[0];
    src_data.width = w;   // w;
    src_data.height = h;  // h;
    // src_data.stride = dstf->stride[0]; // 这是错误的代码
    src_data.stride = srcf->video_frame.stride[0]; // 这是修正后的代码		by graylin2025.8.22

    dst_data.phys_addr = dstf->phys_addr[0];
    dst_data.width = w;   // w;
    dst_data.height = h;  // h;
    dst_data.stride = dstf->stride[0];
    ret = ss_mpi_ive_dma(&handle, &src_data, &dst_data, &ctrl, TD_TRUE);
    if (ret != TD_SUCCESS) {

        return -1;
    }
    ret = ss_mpi_ive_query(handle, &is_finish, is_block);
    while (ret == OT_ERR_IVE_QUERY_TIMEOUT) {
        usleep(100);
        ret = ss_mpi_ive_query(handle, &is_finish, is_block);
    }
    // Copy UV
    src_data.phys_addr = srcf->video_frame.phys_addr[1];
    src_data.width = w;   // w;
    src_data.height = h / 2;  // h;
	// src_data.stride = dstf->stride[0]; // 这是错误的代码
    src_data.stride = srcf->video_frame.stride[1]; // 这是修正后的代码  by graylin2025.08.22
	
    dst_data.phys_addr = dstf->phys_addr[1];
    dst_data.width = w;   // w;
    dst_data.height = h / 2;  // h;
    dst_data.stride = dstf->stride[1]; // 也建议将这里改为 dstf->stride[1] 保持代码规范  by graylin2025.08.22
    ret = ss_mpi_ive_dma(&handle, &src_data, &dst_data, &ctrl, TD_TRUE);
    if (ret != TD_SUCCESS) {

        return -1;
    }
    ret = ss_mpi_ive_query(handle, &is_finish, is_block);
    while (ret == OT_ERR_IVE_QUERY_TIMEOUT) {
        usleep(100);
        ret = ss_mpi_ive_query(handle, &is_finish, is_block);
    }
    return TD_SUCCESS;
}


td_s32 CreateUsrFrame(ot_svp_img* imgAlgo, int w, int h)
{
    int vbsize = w * h * 3 / 2;
    vb_blk = ss_mpi_vb_get_blk(OT_VB_INVALID_POOL_ID, vbsize, TD_NULL);
    imgAlgo->phys_addr[0] = ss_mpi_vb_handle_to_phys_addr(vb_blk);
    imgAlgo->phys_addr[1] = imgAlgo->phys_addr[0] + w * h;
    imgAlgo->virt_addr[0] = (td_u64)(td_u8*)ss_mpi_sys_mmap(
        imgAlgo->phys_addr[0], vbsize);
    imgAlgo->virt_addr[1] = imgAlgo->virt_addr[0] + w * h;
    imgAlgo->stride[0] = w;
    imgAlgo->stride[1] = w;
    imgAlgo->width = w;
    imgAlgo->height = h;
    imgAlgo->type = OT_SVP_IMG_TYPE_YUV420SP;
    return 0;
}


void* sample_drawrec_proc(void* parg) {
    ot_vpss_grp grp = 0;
    ot_vpss_chn chn = 0;
    ot_video_frame_info frame_info;
    td_s32 milli_sec = 40;
    td_s32  ret;
    int policy;
    struct sched_param param;
    pthread_getschedparam(pthread_self(), &policy, &param);
    policy = SCHED_FIFO;
    param.sched_priority = sched_get_priority_min(policy);
    pthread_setschedparam(pthread_self(), policy, &param);

    stYolovDetectObjs* pOut = (stYolovDetectObjs*)malloc(sizeof(stYolovDetectObjs));
    while (nnn_thd_run)
    {
        ot_usleep(1000);
        ret = ss_mpi_vpss_get_chn_frame(grp, chn, &frame_info, milli_sec);
        if (ret != TD_SUCCESS) {
            continue;
        }
        pthread_mutex_lock(&algolock);
        memcpy(pOut, pDrawInfo, sizeof(stYolovDetectObjs));
        pthread_mutex_unlock(&algolock);

        // float scale = 1920.0f / 640.0f; // by graylin2025.08.22
        // float scale_w = (float)g_vo_cfg.image_size.width / g_vi_size.width; // 这是错误的代码
		// float scale_h = (float)g_vo_cfg.image_size.height / g_vi_size.height; // 这是错误的代码
		float scale_w = (float)g_vo_cfg.image_size.width / 640.0f;  // 修正为：从 640 放大到 1920
		float scale_h = (float)g_vo_cfg.image_size.height / 640.0f; // 修正为：从 640 放大到 1080

        for (size_t i = 0; i < pOut->id_count; i++)
        {
            pOut->id_objs[i].x = scale_w * pOut->id_objs[i].x;
            pOut->id_objs[i].y = scale_h * pOut->id_objs[i].y;
            pOut->id_objs[i].w = scale_w * pOut->id_objs[i].w;
            pOut->id_objs[i].h = scale_h * pOut->id_objs[i].h;
        }
		for (size_t i = 0; i < pOut->id_count; i++) {
		// 修正 X 坐标和宽度
		if (pOut->id_objs[i].x < 0) {
			pOut->id_objs[i].w += pOut->id_objs[i].x; // 负数的x会减小宽度
			pOut->id_objs[i].x = 0;
		}
		// 修正 Y 坐标和高度
		if (pOut->id_objs[i].y < 0) {
			pOut->id_objs[i].h += pOut->id_objs[i].y; // 负数的y会减小高度
			pOut->id_objs[i].y = 0;
		}
		// 修正宽度确保不越界
		if (pOut->id_objs[i].x + pOut->id_objs[i].w > frame_info.video_frame.width) {
			pOut->id_objs[i].w = frame_info.video_frame.width - pOut->id_objs[i].x;
		}
		// 修正高度确保不越界
		if (pOut->id_objs[i].y + pOut->id_objs[i].h > frame_info.video_frame.height) {
			pOut->id_objs[i].h = frame_info.video_frame.height - pOut->id_objs[i].y;
		}
	}
        vgsdraw(&frame_info, pOut);
        //DrawOsdInfo(pOut);		//by graylin2025.08.22
        //ret = ss_mpi_vo_send_frame(0, 1, &frame_info, milli_sec);
		ret = ss_mpi_vo_send_frame(0, 0, &frame_info, milli_sec);		//by graylin2025.08.22
        ss_mpi_vpss_release_chn_frame(grp, chn, &frame_info);

    }
    free(pOut);
    return NULL;
}

void* sample_nnnn_proc(void* parg) {
    ot_vpss_grp grp = 0;
    ot_vpss_chn chn = 1;
    ot_video_frame_info frame_info;
    td_s32 milli_sec = 40;
    td_s32  ret;
    printf("%s %d\n", __FUNCTION__, __LINE__);
    nnn_init();
#ifdef FEATURE_SORT
    nnn_feature_init();
    printf("nnn_feature_init success\n");
    deepsort_init();
#endif
    int policy;
    struct sched_param param;
    pthread_getschedparam(pthread_self(), &policy, &param);
    policy = SCHED_FIFO;
    param.sched_priority = sched_get_priority_max(policy);
    pthread_setschedparam(pthread_self(), policy, &param);

    stYolovDetectObjs* pOut = (stYolovDetectObjs*)malloc(sizeof(stYolovDetectObjs));
    ot_svp_img imgAlgo;
    CreateUsrFrame(&imgAlgo, 640, 640);

    int fps = 0;
    int prems = getms();

    while (nnn_thd_run)
    {
        ot_usleep(1000);
        ret = ss_mpi_vpss_get_chn_frame(grp, chn, &frame_info, milli_sec);
        if (ret != TD_SUCCESS) {
            // printf("OT_MPI_VPSS_GetChnFrame err:0x%x\n", ret);
            continue;
        }

        int w = imgAlgo.width;
        int h = imgAlgo.height;
        int framelen = w * h * 3 / 2;
        // void* pvit = ss_mpi_sys_mmap_cached(frame_info.video_frame.phys_addr[0], framelen);
        long start = getms();
        framecpy(&imgAlgo, &frame_info);
        nnn_execute((td_void*)imgAlgo.virt_addr[0], framelen, pOut);
        long nnntm = getms();
#ifdef FEATURE_SORT
        get_boundbox_features(imgAlgo.virt_addr[0], framelen, pOut);
        track_deepsort(pOut);
#endif
        pthread_mutex_lock(&algolock);
        // pDrawInfo->count = 0;
        // pDrawInfo->id_count = 0;
        // for (size_t i = 0; i < pOut->count; i++)
        // {
            // pDrawInfo->objs[i].x = pOut->objs[i].x;
            // pDrawInfo->objs[i].y = pOut->objs[i].y;
            // pDrawInfo->objs[i].w = pOut->objs[i].w;
            // pDrawInfo->objs[i].h = pOut->objs[i].h;
        // }
        // pDrawInfo->id_count = pOut->id_count;
        // for (size_t i = 0; i < pOut->id_count; i++)
        // {
            // pDrawInfo->id_objs[i].id = pOut->id_objs[i].id;
            // pDrawInfo->id_objs[i].x = pOut->id_objs[i].x;
            // pDrawInfo->id_objs[i].y = pOut->id_objs[i].y;
            // pDrawInfo->id_objs[i].w = pOut->id_objs[i].w;
            // pDrawInfo->id_objs[i].h = pOut->id_objs[i].h;
        // }
        // pDrawInfo->count = pOut->count;
        // pDrawInfo->id_count = pOut->id_count;
		memcpy(pDrawInfo, pOut, sizeof(stYolovDetectObjs));		//by graylin2028.08.22
        pthread_mutex_unlock(&algolock);

        long deepsort = getms();
        printf("execution time: %ld(nnn:%ld,deepsort:%ld) ms \n", getms() - start, nnntm - start, deepsort - nnntm);

        ss_mpi_vpss_release_chn_frame(grp, chn, &frame_info);
        fps++;
        if (start - prems >= 1000)
        {
            prems = start;
            printf("=====================================================  nnn  %d fps\n", fps);
            fps = 0;
        }
    }
    if (pOut)
    {
        free(pOut);
    }
    ss_mpi_sys_munmap(imgAlgo.virt_addr[0], imgAlgo.width * imgAlgo.height * 3 / 2);
    ss_mpi_vb_release_blk(vb_blk);
    printf("%s %d\n", __FUNCTION__, __LINE__);
    return NULL;

}
static td_s32 sample_start_vdec(sample_vdec_attr* sample_vdec, td_u32 vdec_chn_num, td_u32 len)
{
    td_s32 ret;

    ret = sample_comm_vdec_start(vdec_chn_num, &sample_vdec[0], len);
    if (ret != TD_SUCCESS) {
        sample_print("start VDEC fail for %#x!\n", ret);
        sample_comm_vdec_stop(vdec_chn_num);
    }
    return ret;
}

static td_void sample_vdec_cmd_ctrl(td_u32 chn_num, vdec_thread_param* vdec_send, pthread_t* vdec_thread,
    td_u32 send_arr_len, td_u32 thread_arr_len)
{
    td_u32 i;
    ot_vdec_chn_status status;
    td_s32 c;

    for (i = 0; (i < chn_num) && (i < send_arr_len) && (i < thread_arr_len); i++) {
        if (vdec_send[i].circle_send == TD_TRUE) {
            goto circle_send;
        }
    }

    sample_comm_vdec_cmd_not_circle_send(chn_num, vdec_send, vdec_thread, send_arr_len, thread_arr_len);
    return;

circle_send:
    getchar();
    return;
}

static td_void sample_send_stream_to_vdec(sample_vdec_attr* sample_vdec, td_u32 arr_len, td_u32 vdec_chn_num,
    const char* stream_name)
{
    td_u32 i;
    vdec_thread_param vdec_send[OT_VDEC_MAX_CHN_NUM];
    pthread_t   vdec_thread[OT_VDEC_MAX_CHN_NUM] = { 0 }; /* 2:thread */
    if (arr_len > OT_VDEC_MAX_CHN_NUM) {
        sample_print("array size(%u) of vdec_send need < %u!\n", arr_len, OT_VDEC_MAX_CHN_NUM);
        return;
    }
    for (i = 0; (i < vdec_chn_num) && (i < arr_len); i++) {
        if (snprintf_s(vdec_send[i].c_file_name, sizeof(vdec_send[i].c_file_name), sizeof(vdec_send[i].c_file_name) - 1,
            stream_name) < 0) {
            return;
        }
        if (snprintf_s(vdec_send[i].c_file_path, sizeof(vdec_send[i].c_file_path), sizeof(vdec_send[i].c_file_path) - 1,
            "%s", SAMPLE_STREAM_PATH) < 0) {
            return;
        }
        vdec_send[i].type = sample_vdec[i].type;
        vdec_send[i].stream_mode = sample_vdec[i].mode;
        vdec_send[i].chn_id = i;
        vdec_send[i].interval_time = 1000; /* 1000: interval time */
        vdec_send[i].pts_init = 0;
        vdec_send[i].pts_increase = 0;
        vdec_send[i].e_thread_ctrl = THREAD_CTRL_START;
        vdec_send[i].circle_send = TD_TRUE;
        vdec_send[i].milli_sec = 0;
        vdec_send[i].min_buf_size = (sample_vdec[i].width * sample_vdec[i].height * 3) >> 1; /* 3:yuv */
        vdec_send[i].fps = 30; /* 30:frame rate */
    }
    sample_comm_vdec_start_send_stream(vdec_chn_num, &vdec_send[0], &vdec_thread[0],
        OT_VDEC_MAX_CHN_NUM, OT_VDEC_MAX_CHN_NUM);

    sample_vdec_cmd_ctrl(vdec_chn_num, &vdec_send[0], &vdec_thread[0],
        OT_VDEC_MAX_CHN_NUM, OT_VDEC_MAX_CHN_NUM);

    sample_comm_vdec_stop_send_stream(vdec_chn_num, &vdec_send[0], &vdec_thread[0],
        OT_VDEC_MAX_CHN_NUM, OT_VDEC_MAX_CHN_NUM);
}
#define SAMPLE_VDEC_COMM_VB_CNT 4
#define UHD_STREAN_WIDTH 3840
#define UHD_STREAM_HEIGHT 2160
static td_s32 sample_init_module_vb(sample_vdec_attr* sample_vdec, td_u32 vdec_chn_num, ot_payload_type type,
    td_u32 len)
{
    td_u32 i;
    td_s32 ret;
    for (i = 0; (i < vdec_chn_num) && (i < len); i++) {
        sample_vdec[i].type = type;
        sample_vdec[i].width = UHD_STREAN_WIDTH;
        sample_vdec[i].height = UHD_STREAM_HEIGHT;
        sample_vdec[i].mode = OT_VDEC_SEND_MODE_FRAME;
        sample_vdec[i].sample_vdec_video.dec_mode = OT_VIDEO_DEC_MODE_IP;
        sample_vdec[i].sample_vdec_video.bit_width = OT_DATA_BIT_WIDTH_8;
        if (type == OT_PT_JPEG) {
            sample_vdec[i].sample_vdec_video.ref_frame_num = 0;
        }
        else {
            sample_vdec[i].sample_vdec_video.ref_frame_num = 2;
        }
        sample_vdec[i].display_frame_num = 2;
        sample_vdec[i].frame_buf_cnt = (type == OT_PT_JPEG) ? (sample_vdec[i].display_frame_num + 1) :
            (sample_vdec[i].sample_vdec_video.ref_frame_num + sample_vdec[i].display_frame_num + 1);
        if (type == OT_PT_JPEG) {
            sample_vdec[i].sample_vdec_picture.pixel_format = OT_PIXEL_FORMAT_YVU_SEMIPLANAR_420;
            sample_vdec[i].sample_vdec_picture.alpha = 255; /* 255:pic alpha value */
        }
    }
    ret = sample_comm_vdec_init_vb_pool(vdec_chn_num, &sample_vdec[0], len);
    if (ret != TD_SUCCESS) {
        sample_print("init mod common vb fail for %#x!\n", ret);
        return ret;
    }
    return ret;
}

static td_s32 sample_init_sys_and_vb(sample_vdec_attr* sample_vdec, td_u32 vdec_chn_num, ot_payload_type type,
    td_u32 len)
{
    ot_vb_cfg vb_cfg;
    ot_pic_buf_attr buf_attr = { 0 };
    td_s32 ret;

    buf_attr.align = OT_DEFAULT_ALIGN;
    buf_attr.bit_width = OT_DATA_BIT_WIDTH_8;
    buf_attr.compress_mode = OT_COMPRESS_MODE_SEG;
    buf_attr.height = 1920;
    buf_attr.width = 1080;
    buf_attr.pixel_format = OT_PIXEL_FORMAT_YVU_SEMIPLANAR_420;

    (td_void)memset_s(&vb_cfg, sizeof(ot_vb_cfg), 0, sizeof(ot_vb_cfg));
    vb_cfg.max_pool_cnt = 1;
    vb_cfg.common_pool[0].blk_cnt = SAMPLE_VDEC_COMM_VB_CNT * vdec_chn_num;
    vb_cfg.common_pool[0].blk_size = ot_common_get_pic_buf_size(&buf_attr);
    ret = sample_comm_sys_init(&vb_cfg);
    if (ret != TD_SUCCESS) {
        sample_print("init sys fail for %#x!\n", ret);
        sample_comm_sys_exit();
        return ret;
    }
    ret = sample_init_module_vb(&sample_vdec[0], vdec_chn_num, type, len);
    if (ret != TD_SUCCESS) {
        sample_print("init mod vb fail for %#x!\n", ret);
        sample_comm_vdec_exit_vb_pool();
        sample_comm_sys_exit();
        return ret;
    }
    return ret;
}


static td_s32 sample_vio_all(td_void)
{
    td_s32 ret;
    ot_vi_vpss_mode_type mode_type = OT_VI_OFFLINE_VPSS_OFFLINE;
    ot_vi_video_mode video_mode = OT_VI_VIDEO_MODE_NORM;
    const ot_vi_pipe vi_pipe = 0;
    const ot_vi_chn vi_chn = 0;
    ot_vpss_grp vpss_grp[1] = { 0 };
    const td_u32 grp_num = 1;
    const ot_vpss_chn vpss_chn = 0;
    sample_vi_cfg vi_cfg;
    sample_sns_type sns_type;
    ot_size in_size;
#if 0
    ret = sample_vio_sys_init(mode_type, video_mode, VB_YUV_ROUTE_CNT, VB_LINEAR_RAW_CNT);
    if (ret != TD_SUCCESS) {
        goto sys_init_failed;
    }
    sns_type = SENSOR0_TYPE;
    sample_comm_vi_get_size_by_sns_type(sns_type, &in_size);
    sample_comm_vi_get_default_vi_cfg(sns_type, &vi_cfg);
    ret = sample_comm_vi_start_vi(&vi_cfg);
    if (ret != TD_SUCCESS) {
        goto start_vi_failed;
    }
    sample_comm_vi_bind_vpss(vi_pipe, vi_chn, vpss_grp[0], vpss_chn);
#else
    sample_vdec_attr sample_vdec[OT_VDEC_MAX_CHN_NUM];
    td_u32 vdec_chn_num = 1;
    ret = sample_init_sys_and_vb(&sample_vdec[0], vdec_chn_num, OT_PT_H264, OT_VDEC_MAX_CHN_NUM);
    if (ret != TD_SUCCESS) {
        return ret;
    }
    ret = sample_start_vdec(&sample_vdec[0], vdec_chn_num, OT_VDEC_MAX_CHN_NUM);
    ret = sample_comm_vdec_bind_vpss(0, vpss_grp[0]);
#endif

    in_size.width = 1920;
    in_size.height = 1080;

    ret = sample_vio_start_vpss(vpss_grp[0], &in_size);
    if (ret != TD_SUCCESS) {
        goto start_vpss_failed;
    }

    ret = sample_vio_start_venc_and_vo(vpss_grp, grp_num, &in_size);
    if (ret != TD_SUCCESS) {
        goto start_venc_and_vo_failed;
    }

    nnn_thd_run = 1;
    pDrawInfo = (stYolovDetectObjs*)malloc(sizeof(stYolovDetectObjs));
    pDrawInfo->count = 0;
    pthread_create(&nnn_pid, 0, sample_nnnn_proc, NULL);
    pthread_create(&vodrawrc_pid, 0, sample_drawrec_proc, NULL);
    UiAppMain();
    sample_send_stream_to_vdec(&sample_vdec[0], OT_VDEC_MAX_CHN_NUM, vdec_chn_num, "3840x2160_8bit.h264");

    sample_get_char();
    UiAppMainStop();
    nnn_thd_run = 0;
    pthread_join(nnn_pid, 0);
    pthread_join(vodrawrc_pid, 0);
    free(pDrawInfo);

    sample_vio_stop_venc_and_vo(vpss_grp, grp_num);

start_venc_and_vo_failed:
    sample_vio_stop_vpss(vpss_grp[0]);
start_vpss_failed:
#if 0
    sample_comm_vi_un_bind_vpss(vi_pipe, vi_chn, vpss_grp[0], vpss_chn);
    sample_comm_vi_stop_vi(&vi_cfg);

#else
    sample_comm_vdec_un_bind_vpss(0, vpss_grp[0]);
    sample_comm_vdec_stop(vdec_chn_num);
    sample_comm_vdec_exit_vb_pool();
#endif    
start_vi_failed:
    sample_comm_sys_exit();
sys_init_failed:
    return ret;
}

static td_s32 sample_zestps_start_vo(ot_vpss_grp grp,ot_vpss_chn vpss_chn,ot_vo_chn vo_chn)
{
    td_s32 ret;
    sample_vo_mode vo_mode = VO_MODE_1MUX;
    ot_vo_layer vo_layer = 0;
    sample_vio_start_vo(vo_mode);
    ret = sample_comm_vpss_bind_vo(grp,vpss_chn,vo_layer,vo_chn);
    return ret;
}

static td_void sample_zestps_stop_vo(ot_vpss_grp vpss_grp,ot_vpss_chn vpss_chn,ot_vo_chn vo_chn)
{
    ot_vo_layer vo_layer = 0;
    sample_comm_vpss_un_bind_vo(vpss_grp,vpss_chn,vo_layer,vo_chn);
    sample_vio_stop_vo();
}

static td_s32 my_sample_all(td_void)
{
    td_s32 ret;
    ot_vi_vpss_mode_type mode_type = OT_VI_OFFLINE_VPSS_OFFLINE;
    ot_vi_video_mode video_mode = OT_VI_VIDEO_MODE_NORM;
    const ot_vi_pipe vi_pipe = 0;
    const ot_vi_chn vi_chn = 0;
    ot_vpss_grp vpss_grp[2] = { 0,1 };
    const ot_vpss_chn vpss_chn = 0;
    sample_vi_cfg vi_cfg;
    sample_sns_type sns_type;
    ot_size vdec_size;
    const ot_size vi_size;
    ot_venc_chn venc_chn[1] = {0};
    td_u32 venc_chn_num = 1;
#if 1
    ret = sample_vio_sys_init(mode_type, video_mode, VB_YUV_ROUTE_CNT, VB_LINEAR_RAW_CNT);
    if (ret != TD_SUCCESS) {
        goto sys_init_failed;
    }
    sns_type = SENSOR0_TYPE;
    sample_comm_vi_get_size_by_sns_type(sns_type,&vi_size);
    sample_comm_vi_get_default_vi_cfg(sns_type,&vi_cfg);
    sample_comm_vi_start_vi(&vi_cfg);

    sample_comm_vi_bind_vpss(vi_pipe,vi_chn,vpss_grp[1],vpss_chn);
    sample_vio_start_vpss(vpss_grp[1],&vi_size);

    sample_vdec_attr sample_vdec[OT_VDEC_MAX_CHN_NUM];
    td_u32 vdec_chn_num = 1;
    ret = sample_init_sys_and_vb(&sample_vdec[0], vdec_chn_num, OT_PT_H264, OT_VDEC_MAX_CHN_NUM);
    if (ret != TD_SUCCESS) {
        return ret;
    }
    ret = sample_start_vdec(&sample_vdec[0], vdec_chn_num, OT_VDEC_MAX_CHN_NUM);
    ret = sample_comm_vdec_bind_vpss(0, vpss_grp[0]);
#endif

    vdec_size.width = 1920;
    vdec_size.height = 1080;

    ret = sample_vio_start_vpss(vpss_grp[0], &vdec_size);
    if (ret != TD_SUCCESS) {
        goto start_vpss_failed;
    }
#if 1
    ret = sample_zestps_start_vo(vpss_grp[0],vpss_chn,0);
    if(ret != TD_SUCCESS){
        goto vo_start_failed;
    }
#endif
    nnn_thd_run = 1;
    pDrawInfo = (stYolovDetectObjs*)malloc(sizeof(stYolovDetectObjs));
    pDrawInfo->count = 0;
    pthread_create(&nnn_pid, 0, sample_nnnn_proc, NULL);
    pthread_create(&vodrawrc_pid, 0, sample_drawrec_proc, NULL);
    UiAppMain();
#if 1
    sample_vio_start_venc(&venc_chn[0],venc_chn_num,&vi_size);
    sample_comm_vpss_bind_venc(vpss_grp[1],vpss_chn,venc_chn[0]);
#endif
   
    sample_send_stream_to_vdec(&sample_vdec[0], OT_VDEC_MAX_CHN_NUM, vdec_chn_num, "3840x2160_8bit.h264");

    sample_get_char();
    UiAppMainStop();
    nnn_thd_run = 0;
    pthread_join(nnn_pid, 0);
    pthread_join(vodrawrc_pid, 0);
    free(pDrawInfo);    
#if 1
    sample_zestps_stop_vo(vpss_grp[0],vpss_chn,0);
    sample_vio_stop_venc(venc_chn,venc_chn_num);
    sample_comm_vpss_un_bind_venc(vpss_grp[1],vpss_chn,venc_chn);
#endif
vo_start_failed:
    sample_vio_stop_vpss(vpss_grp[0]);
start_vpss_failed:
#if 1
    sample_comm_vi_un_bind_vpss(vi_pipe, vi_chn, vpss_grp[1], vpss_chn);
    sample_comm_vi_stop_vi(&vi_cfg);
    sample_comm_vdec_un_bind_vpss(0, vpss_grp[0]);
    sample_comm_vdec_stop(vdec_chn_num);
    sample_comm_vdec_exit_vb_pool();
#endif    
start_vi_failed:
    sample_comm_sys_exit();
sys_init_failed:
    return ret;
}

static td_s32 vio_sort_sample(td_void)
{
    td_s32 ret;
    ot_vi_vpss_mode_type mode_type = OT_VI_OFFLINE_VPSS_OFFLINE;
    ot_vi_video_mode video_mode = OT_VI_VIDEO_MODE_NORM;
    td_u32 yuv_cnt = VB_YUV_ROUTE_CNT;
    td_u32 raw_cnt = VB_LINEAR_RAW_CNT;
    //sample_sns_type sns_type = OV_OS04A10_MIPI_4M_30FPS_12BIT;
    sample_sns_type sns_type = OV_OS08A20_MIPI_8M_30FPS_12BIT;
    sample_vi_cfg vi_cfg;
    ot_size vi_size;
    ot_vpss_grp vpss_grp[1] = {0};
    ot_vpss_chn vpss_chn = 0;
    ot_vi_pipe vi_pipe = 0;
    ot_vi_chn vi_chn = 0;
    ot_vo_chn vo_chn = 0;
    td_u32 grp_num = 1;

    ret = sample_vio_sys_init(mode_type,video_mode,yuv_cnt,raw_cnt);
    if(ret != TD_SUCCESS){
        goto sys_init_failed;
    }
    sample_comm_vi_get_size_by_sns_type(sns_type,&vi_size);
	memcpy(&g_vi_size, &vi_size, sizeof(ot_size)); // by graylin2025.08.22
    sample_comm_vi_get_default_vi_cfg(sns_type,&vi_cfg);
    ret = sample_comm_vi_start_vi(&vi_cfg);
    if(ret != TD_SUCCESS){
        goto vi_start_failed;
    }

    ret = sample_comm_vi_bind_vpss(vi_pipe,vi_chn,vpss_grp[0],vpss_chn);
    if(ret != TD_SUCCESS){
        goto vi_bind_vpss_failed;
    }
    ret = sample_vio_start_vpss(vpss_grp[0],&vi_size);
    if(ret != TD_SUCCESS){
        goto vpss_start_failed;
    }
    
    nnn_thd_run = 1;
    pDrawInfo = (stYolovDetectObjs*)malloc(sizeof(stYolovDetectObjs));
    // pDrawInfo->count = 0; // 这是旧代码
	memset(pDrawInfo, 0, sizeof(stYolovDetectObjs)); //by graylin2025.08.22
    pthread_create(&nnn_pid, 0, sample_nnnn_proc, NULL);
    pthread_create(&vodrawrc_pid, 0, sample_drawrec_proc, NULL);
    //UiAppMain();		//by graylin2025.08.22

    ret = sample_vio_start_venc_and_vo(vpss_grp,grp_num,&vi_size);
    if(ret != TD_SUCCESS){
        goto vpss_bind_vo_failed;
    }

    sample_get_char();
    //UiAppMainStop();		//by graylin2025.08.22
    nnn_thd_run = 0;
    pthread_join(nnn_pid, 0);
    pthread_join(vodrawrc_pid, 0);
    free(pDrawInfo);    
    sample_vio_stop_venc_and_vo(vpss_grp,grp_num);
    return ret;
vpss_bind_vo_failed:
    sample_vio_stop_vpss(vpss_grp[0]);
vpss_start_failed:
    sample_comm_vi_un_bind_vpss(vi_pipe,vi_chn,vpss_grp[0],vpss_chn);
vi_bind_vpss_failed:
    sample_comm_vi_stop_vi(&vi_cfg);
vi_start_failed:
    sample_comm_sys_exit();
sys_init_failed:
    return ret;
}

static td_s32 vgs_demo(td_void)
{
    td_s32 ret;
    ot_vi_vpss_mode_type mode_type = OT_VI_OFFLINE_VPSS_OFFLINE;
    ot_vi_video_mode video_mode = OT_VI_VIDEO_MODE_NORM;
    td_u32 yuv_cnt = VB_YUV_ROUTE_CNT;
    td_u32 raw_cnt = VB_LINEAR_RAW_CNT;
    sample_sns_type sns_type = OV_OS04A10_MIPI_4M_30FPS_12BIT;
    ot_size vi_size;
    sample_vi_cfg vi_cfg;
    ot_vgs_handle handle;
    ot_vgs_task_attr task = {0};
    td_u32 draw_line_num = 1;
    ot_vgs_line vgs_line[draw_line_num];
    ot_vo_chn vo_chn = 0;
    ot_vi_pipe vi_pipe = 0;
    ot_vi_chn vi_chn = 0;
    ot_vpss_grp vpss_grp[1] = {0};
    ot_vpss_chn vpss_chn = 0;
    ret = sample_vio_sys_init(mode_type,video_mode,yuv_cnt,raw_cnt);
    if(ret != TD_SUCCESS){
        goto sys_init_failed;
    }
    sample_comm_vi_get_size_by_sns_type(sns_type,&vi_size);
    sample_comm_vi_get_default_vi_cfg(sns_type,&vi_cfg);
    sample_comm_vi_start_vi(&vi_cfg);

    ret = sample_comm_vi_bind_vpss(vi_pipe,vi_chn,vpss_grp[0],vpss_chn);
    if(ret != TD_SUCCESS){
        goto vi_bind_vpss_failed;
    }
    ret = sample_vio_start_vpss(vpss_grp[0],&vi_size);
    if(ret != TD_SUCCESS){
        goto vpss_start_failed;
    }

    ret = ss_mpi_vgs_begin_job(&handle);
    ot_video_frame_info frame_info;
    ss_mpi_vpss_get_chn_frame(vpss_grp[0],vpss_chn,&frame_info,1000);

    memcpy_s(&task.img_in,sizeof(ot_video_frame_info),1,sizeof(ot_video_frame_info));
    memcpy_s(&task.img_out,sizeof(ot_video_frame_info),1,sizeof(ot_video_frame_info));
    vgs_line[0].color = 0;
    vgs_line[0].end_point.x = 200;
    vgs_line[0].end_point.y = 200;
    vgs_line[0].start_point.x = 100;
    vgs_line[0].start_point.y = 100;

    ret = ss_mpi_vgs_add_draw_line_task(handle,&task,&vgs_line[0],draw_line_num);

    ret = ss_mpi_vgs_end_job(handle);

    sample_zestps_start_vo(vpss_grp[0],vpss_chn,vo_chn);

    sample_get_char();
    sample_zestps_stop_vo(vpss_grp[0],vpss_chn,vo_chn);
    return ret;
vpss_start_failed:
    sample_comm_vi_un_bind_vpss(vi_pipe,vi_chn,vpss_grp[0],vpss_chn);
vi_bind_vpss_failed:
    sample_comm_vi_stop_vi(&vi_cfg);
sys_init_failed:
    return ret;
}

static td_void sample_vio_handle_sig(td_s32 signo)
{
    if (signo == SIGINT || signo == SIGTERM) {
        g_sig_flag = 1;
    }
}

static td_void sample_register_sig_handler(td_void(*sig_handle)(td_s32))
{
    struct sigaction sa;

    (td_void)memset_s(&sa, sizeof(struct sigaction), 0, sizeof(struct sigaction));
    sa.sa_handler = sig_handle;
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, TD_NULL);
    sigaction(SIGTERM, &sa, TD_NULL);
}

td_s32 main(td_s32 argc, td_char* argv[])
{
    td_s32 ret;
    sample_register_sig_handler(sample_vio_handle_sig);
    ret = vio_sort_sample();
    if ((ret == TD_SUCCESS) && (g_sig_flag == 0)) {
        printf("\033[0;32mprogram exit normally!\033[0;39m\n");
    }
    else {
        printf("\033[0;31mprogram exit abnormally!\033[0;39m\n");
    }
    exit(ret);
}
