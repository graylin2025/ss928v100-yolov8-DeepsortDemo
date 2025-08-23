#ifndef _WRAPPERNCNN_H__
#define _WRAPPERNCNN_H__
#include "detectobjs.h"
#ifdef __cplusplus
extern "C" {
#endif

/*
JPG or PNG chang to yuv420sp W=640 scale
*/
int ncnn_convertimg_yolov5s(const char* jpg,const char* yuvpath);
int ncnn_result(float *src,unsigned int len,stYolovDetectObjs* pOut);

int ncnn_result_yolov8(float *src,unsigned int len,stYolovDetectObjs* pOut);

#ifdef __cplusplus
}
#endif
#endif