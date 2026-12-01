// The spectrum as AnimeLogon had it built in before it was written in format 2
// (common/components/spectrum.alc): a format 1 component whose settings each stand for one value of
// its <spectrum>, with a switch that turns one value on and off, and a shadow. The tests of format 1's
// settings page use it as a component of that shape, and its keys are those 1.0 kept a placement's
// values under.
#pragma once

inline const wchar_t *const kFormat1Spectrum = LR"(<?xml version="1.0" encoding="utf-8"?>
<component format="1" name="音频频谱" author="AnimeLogon">
  <settings>
    <choice id="position" label="位置" detail="边距随分辨率自动调整。" default="bottom">
      <option value="top-left" label="左上"/>
      <option value="top" label="上方居中"/>
      <option value="top-right" label="右上"/>
      <option value="left" label="左侧居中"/>
      <option value="center" label="居中"/>
      <option value="right" label="右侧居中"/>
      <option value="bottom-left" label="左下"/>
      <option value="bottom" label="下方居中"/>
      <option value="bottom-right" label="右下"/>
    </choice>
    <number id="size" label="大小" detail="频谱的高度，以屏幕高度的百分比计。" default="6" min="2" max="30" step="0.1"/>
    <number id="width" label="宽度" detail="以频谱高度的倍数计；超出屏幕宽度时，与屏幕同宽。" default="13" min="2" max="80" step="0.1"/>
    <choice id="mode" label="样式" default="bars">
      <option value="bars" label="柱形"/>
      <option value="line" label="曲线"/>
      <option value="area" label="填充曲线"/>
    </choice>
    <choice id="direction" label="方向" detail="频段自基线伸展的方向；双向时自中线向两侧伸展。" default="up">
      <option value="up" label="向上"/>
      <option value="down" label="向下"/>
      <option value="both" label="双向"/>
    </choice>
    <number id="bands" label="频段数量" default="64" min="8" max="128" step="1"/>
    <colors id="colors" label="颜色" detail="渐变的各个颜色及其位置；只有一个颜色时为纯色。" default="#8FD3FF 0%, #C6B9FF 50%, #F3A6FF 100%"/>
    <choice id="gradient" label="渐变方向" detail="水平自左向右；垂直自基线向顶端；按高度时每个柱形取其高度对应的颜色。" default="horizontal">
      <option value="horizontal" label="水平"/>
      <option value="vertical" label="垂直"/>
      <option value="level" label="按高度"/>
    </choice>
    <number id="flow" label="颜色流动" detail="颜色沿渐变方向往返一次所需的秒数；为 0 时不流动。" default="0" min="0" max="30" step="0.5"/>
    <number id="sensitivity" label="灵敏度" detail="数值越大，较轻的声音也会使频段升得越高。" default="1" min="0.1" max="5" step="0.05"/>
    <number id="smoothing" label="平滑度" detail="数值越大，频段的升降越平缓。" default="0.5" min="0" max="0.95" step="0.01"/>
    <toggle id="hide" label="无声音时隐藏" detail="没有声音播放时，频谱淡出。" default="off" on="0" off="1"/>
  </settings>
  <panel anchor="$position" size="$size" margin="5">
    <line>
      <spectrum label="频谱" length="$width" bands="$bands" mode="$mode" direction="$direction" colors="$colors" gradient="$gradient" flow="$flow" sensitivity="$sensitivity" smoothing="$smoothing" idle-opacity="$hide" gap="0.35" radius="0.5" floor="0.05"/>
    </line>
    <shadow label="阴影" blur="0.06" opacity="0.25" y="0.02"/>
  </panel>
</component>
)";
