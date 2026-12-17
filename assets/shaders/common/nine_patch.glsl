// 九宫格单轴映射（docs/road_map/NINE_PATCH_TEXTURE_PROPOSAL.md §4.4）。
// pixel: 控件内像素坐标（左上原点，y 向下）; drawPx: 控件该轴尺寸;
// srcPx: 源区域该轴像素尺寸; marginBegin/marginEnd: 源图像素边框（未缩放）;
// borderScale: 控件小于边框之和时四角等比压缩的系数（>= 1 时原尺寸）;
// mode: 0 拉伸 / 1 平铺 / 2 整数平铺。返回源区域内该轴的归一化坐标。
// 函数自带 highp 限定，不依赖引入方的默认精度。
highp float mapNinePatchAxis(highp float pixel, highp float drawPx, highp float srcPx,
                             highp float marginBegin, highp float marginEnd,
                             highp float borderScale, int mode) {
    highp float drawBegin = marginBegin * borderScale;
    highp float drawEnd = marginEnd * borderScale;
    if (pixel < drawBegin) {
        // 起始边框区：绘制侧线性映射回源侧（整角压缩，不裁切）
        return (pixel / max(drawBegin, 0.0001)) * (marginBegin / srcPx);
    }
    if (pixel >= drawPx - drawEnd) {
        // 结束边框区
        return (srcPx - marginEnd + (pixel - (drawPx - drawEnd)) / max(drawEnd, 0.0001) * marginEnd) / srcPx;
    }
    highp float dstLen = max(drawPx - drawBegin - drawEnd, 1.0);
    highp float tileLen = max(srcPx - marginBegin - marginEnd, 0.0);
    highp float local = pixel - drawBegin;
    if (mode == 0 || tileLen < 1.0) {
        // 拉伸；可平铺长度不足 1 像素时收口区间上下颠倒，退回拉伸
        highp float ratio = local / dstLen;
        return (marginBegin + ratio * tileLen) / srcPx;
    }
    highp float ofs;
    if (mode == 1) {
        ofs = mod(local, tileLen);
    } else {
        // 整数平铺：份数取整，每份略微缩放，不出现截断
        highp float count = max(1.0, floor(dstLen / tileLen + 0.5));
        ofs = fract(local * count / dstLen) * tileLen;
    }
    // 半纹素收口：线性过滤下平铺边界不再混到相邻那份的另一头
    ofs = clamp(ofs, 0.5, max(tileLen - 0.5, 0.5));
    return (marginBegin + ofs) / srcPx;
}
