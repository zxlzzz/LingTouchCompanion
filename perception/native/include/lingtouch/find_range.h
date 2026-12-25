#pragma once
#include "lingtouch/modules.h"
#include "lingtouch/session.h"
#include <algorithm>
#include <cmath>

namespace lingtouch::finding {
struct Box { double x,y,w,h; };
struct Hit { double x,y,z; };

inline bool valid(const CameraIntrinsics& k,int w,int h) {
  return k.width==w && k.height==h && k.fx>0 && k.fy>0 &&
         std::isfinite(k.fx+k.fy+k.cx+k.cy);
}
inline void distort(const CameraIntrinsics& k,double x,double y,double& u,double& v) {
  double r=x*x+y*y, a=1+r*(k.k1+r*(k.k2+r*k.k3));
  u=x*a+2*k.p1*x*y+k.p2*(r+2*x*x);
  v=y*a+2*k.p2*x*y+k.p1*(r+2*y*y);
}
// Project raw depth samples into the calibrated RGB plane. Coordinates in mm.
inline bool sample(const FrameBundle& frame,Box b,Hit& hit) {
  if(!frame.calibration || !frame.calibration->color || !frame.color ||
     !(b.x>=0 && b.x<1 && b.y>=0 && b.y<1 && b.w>0 && b.h>0 && b.w<=2 && b.h<=2))return false;
  const auto& d=frame.depth;
  const auto& k=frame.calibration->depth;
  const auto& rgb=*frame.calibration->color;
  const auto& c=rgb.intrinsics;
  auto sz=frame.color->resolution;
  if(!valid(k,d.width,d.height) || !valid(c,sz.width,sz.height) ||
     d.width<=0 || d.height<=0 || d.depth_mm.size()!=size_t(d.width)*d.height)return false;
  const auto& r=rgb.rgb_from_depth_rotation;
  const auto& t=rgb.rgb_from_depth_translation_mm;
  std::vector<Hit> points;
  for(int j=0;j<d.height;j+=3)for(int i=0;i<d.width;i+=3) {
    double z=d.depth_mm[j*d.width+i];
    if(z<100 || z>5000)continue;
    double a=(i-k.cx)/k.fx,b0=(j-k.cy)/k.fy,x=a,y=b0,u,v;
    for(int n=0;n<5;++n){distort(k,x,y,u,v);x+=a-u;y+=b0-v;}
    distort(k,x,y,u,v);
    if(!(std::abs(a-u)+std::abs(b0-v)<0.002))continue;
    if(frame.calibration->depth_meaning==DepthMeaning::kRadialDistance)z/=std::sqrt(1+x*x+y*y);
    x*=z;y*=z;
    double X=r[0]*x+r[1]*y+r[2]*z+t[0],Y=r[3]*x+r[4]*y+r[5]*z+t[1],Z=r[6]*x+r[7]*y+r[8]*z+t[2];
    if(!(Z>0))continue;
    distort(c,X/Z,Y/Z,u,v);
    if(std::abs((u*c.fx+c.cx)/c.width-b.x)<0.2*b.w &&
       std::abs((v*c.fy+c.cy)/c.height-b.y)<0.2*b.h)points.push_back({x,y,z});
  }
  if(points.size()<9)return false;
  auto mid=points.begin()+points.size()/2;
  std::nth_element(points.begin(),mid,points.end(),[](Hit a,Hit b){return a.z<b.z;});
  hit=*mid;
  size_t near=0;
  for(auto p:points)if(std::abs(p.z-hit.z)<std::max(40.,hit.z*0.08))++near;
  return near*5>=points.size()*3;
}
inline bool horizontal(Hit p,const GroundEstimate& ground,FindUpdate& update) {
  auto n=ground.normal;
  double l=std::hypot(n[0],n[1]);
  if(!ground.ok || !(l>0.2 && std::abs(l*l+n[2]*n[2]-1)<0.02))return false;
  double right=(-n[1]*p.x+n[0]*p.y)/l;
  double forward=l*p.z-n[2]*(n[0]*p.x+n[1]*p.y)/l;
  if(!(forward>0))return false;
  update.distance_m=std::hypot(right,forward)*0.001;
  update.bearing_deg=std::atan2(right,forward)*180/3.141592653589793;
  return true;
}
} // namespace
