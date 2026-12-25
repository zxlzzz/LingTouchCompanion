#include "lingtouch/find_range.h"
#include <cassert>
#include <iostream>
using namespace lingtouch;
using namespace lingtouch::finding;
int main(){
  FrameBundle f;
  f.color.emplace();
  f.color->resolution={960,540};
  f.depth.width=640;f.depth.height=480;
  f.depth.depth_mm.assign(640*480,600);
  Hit p{};
  Box b{.6,.5,.12,.14};
  assert(!sample(f,b,p));
  auto k=std::make_shared<CameraCalibration>();
  f.calibration=k;k->depth={640,480,400,400,320,240};
  k->color.emplace();auto& c=*k->color;
  c.intrinsics={960,540,600,600,480,270};
  c.rgb_from_depth_rotation={1,0,0,0,1,0,0,0,1};
  c.rgb_from_depth_translation_mm={96,0,0};
  assert(sample(f,b,p) && p.z==600 && std::abs(p.x)<25);
  GroundEstimate g;g.ok=true;g.normal={0,-1,0};
  FindUpdate u;
  assert(horizontal({300,0,400},g,u) && std::abs(u.distance_m-.5)<.001 && u.bearing_deg>36);
  // Camera height can exceed the configured reach. Only ground-plane distance
  // should contribute to the decision.
  constexpr double reach = 0.8;
  const Hit inside{0,850,790};
  assert(std::hypot(inside.y, inside.z) * .001 > reach);
  assert(horizontal(inside,g,u) && u.distance_m <= reach);
  assert(horizontal({0,850,810},g,u) && u.distance_m > reach);
  assert(!horizontal(p,GroundEstimate{},u));
  c.intrinsics.width=640;assert(!sample(f,b,p));c.intrinsics.width=960;
  f.depth.depth_mm.assign(640*480,0);assert(!sample(f,b,p));
  f.depth.depth_mm.clear();assert(!sample(f,b,p));
  std::cout<<"RGB-D projection, invalid depth, dimensions and bearing passed\n";
}
