"""Render saved measurements; all RGB/depth originals remain beside the sheet."""
import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont


def font(size):
    return ImageFont.truetype('C:/Windows/Fonts/simsun.ttc',size)


def render(folder):
    state=json.loads((folder/'result.json').read_text(encoding='utf-8'))
    bits=np.asarray(state['matrix'],dtype=np.uint8)
    counts=np.asarray(state['obstacle_subblocks'],dtype=np.uint8)
    fine=np.asarray(state['fine_obstacles'],dtype=np.uint8)
    assert bits.shape==(6,9) and fine.shape==(24,36)
    assert np.array_equal(bits,counts>=state['k'])
    assert np.array_equal(fine.reshape(6,4,9,4).sum(axis=(1,3)),counts)
    dots=Image.new('RGB',(600,420),'white')
    draw=ImageDraw.Draw(dots)
    draw.text((20,2),'远 3.4 m',font=font(20),fill='black')
    draw.text((20,389),'近 1.0 m',font=font(20),fill='black')
    for row in range(6):
        for col in range(9):
            x,y=44+63*col,58+61*row
            draw.ellipse((x-20,y-20,x+20,y+20),fill='black' if bits[row,col] else 'white',outline='black',width=2)
    dots.save(folder/'dots.png')
    sheet=Image.new('RGB',(1280,1500),'white')
    draw=ImageDraw.Draw(sheet)
    draw.text((24,16),'CS30 + IMU 相对姿态校正 · 真实场景',font=font(29),fill='black')
    draw.text((24,57),f'高度 {state["camera_height_m"]:.2f} m  |  下俯 {state["pitch_down_deg"]:.2f}°  |  横滚 {state["roll_right_down_deg"]:.2f}°  |  K={state["k"]}',font=font(21),fill='black')
    panels=[('RGB 原图',folder/'rgb.jpg'),('原始深度（黑色为无效）',folder/'depth.jpg'),
            ('校正到水平视角的深度',folder/'level.jpg'),('10 cm 障碍小格：上远下近',folder/'fine.jpg'),
            ('最终 9×6 黑白点阵',folder/'dots.png')]
    for i,(title,path) in enumerate(panels):
        x=24+(i%2)*630
        y=105+(i//2)*455
        draw.text((x+10,y+9),title,font=font(23),fill='black')
        draw.rectangle((x,y,x+606,y+436),outline='#999999',width=1)
        image=Image.open(path).convert('RGB')
        image.thumbnail((586,375))
        sheet.paste(image,(x+10+(586-image.width)//2,y+50+(375-image.height)//2))
    x,y=664,1032
    lines=[f'帧号：{state["frame_id"]}',f'有效深度比例：{100*state["valid_depth_fraction"]:.1f}%',
           f'目标区域原始像素：{state["roi_pixels_before_filter"]}',
           f'去噪后有效像素：{state["filtered_pixels"]}',
           f'反光可疑像素（排除）：{state["reflection_suspect_pixels"]}',
           f'点亮 {int(bits.sum())} / 54；未知 {state["unknown_cells"]} / 54',
           f'处理耗时：{state["process_ms"]:.0f} ms',
           '左右 ±1.8 m；前方 1.0–3.4 m',
           '每个大格 40 cm；达到 K 个小格才点亮',
           '空心点可能未观测，不表示可以通行。',
           '流程不运行 YOLO，不拟合地面。']
    for line in lines:
        draw.text((x,y),line,font=font(21),fill='black')
        y+=33
    sheet.save(folder/'comparison.png')
    print(folder/'comparison.png')
    print('PASS 10 cm evidence -> 16-cell counts -> K -> 9x6 bits verified')


if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('snapshot',type=Path)
    render(parser.parse_args().snapshot)
