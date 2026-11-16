#include "lingtouch/find.h"
#include "lingtouch/perception/ground_fit.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <random>
#include <chrono>
#include <sstream>
#include <map>
#include <tuple>

namespace lingtouch {
namespace {
double dot(const Point3 &a, const Point3 &b) {
  return a.x * b.x + a.y * b.y + a.z * b.z;
}
Point3 cross(const Point3 &a, const Point3 &b) {
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
Point3 sub(const Point3 &a, const Point3 &b) {
  return {a.x - b.x, a.y - b.y, a.z - b.z};
}
double median(std::vector<double> v) {
  if (v.empty())
    return 0;
  auto m = v.begin() + v.size() / 2;
  std::nth_element(v.begin(), m, v.end());
  double result=*m;
  if(v.size()%2==0) result=(result+*std::max_element(v.begin(),m))/2;
  return result;
}
// Raw VGA JPEG includes RGB distortion; measured full-frame independent x/y
// scaling.
void project(const CameraIntrinsics &k, const Point3 &p, double &u, double &v) {
  const double x = p.x / p.z, y = p.y / p.z, r = x * x + y * y;
  const double a = 1 + k.k1 * r + k.k2 * r * r + k.k3 * r * r * r;
  u = k.fx * (x * a + 2 * k.p1 * x * y + k.p2 * (r + 2 * x * x)) + k.cx;
  v = k.fy * (y * a + k.p1 * (r + 2 * y * y) + 2 * k.p2 * x * y) + k.cy;
}
Point3 rgb_point(const cs30::Calibration &c, const Point3 &p) {
  const auto &r = c.rgb_from_depth_rotation;
  const auto &t = c.rgb_from_depth_translation;
  return {r[0] * p.x + r[1] * p.y + r[2] * p.z + t[0] / 1000,
          r[3] * p.x + r[4] * p.y + r[5] * p.z + t[1] / 1000,
          r[6] * p.x + r[7] * p.y + r[8] * p.z + t[2] / 1000};
}
bool local_plane(const std::vector<Point3> &ps, std::array<double, 3> &n,
                 double &d, double &rms, int &count) {
  if (ps.size() < 40)
    return false;
  std::mt19937 rng(7331);
  size_t best = 0;
  Point3 bn{};
  double bd = 0;
  for (int k = 0; k < 200; k++) {
    auto a = ps[rng() % ps.size()], b = ps[rng() % ps.size()],
         c = ps[rng() % ps.size()];
    auto nn = cross(sub(b, a), sub(c, a));
    double len = std::sqrt(dot(nn, nn));
    if (len < 1e-6)
      continue;
    nn = {nn.x / len, nn.y / len, nn.z / len};
    double dd = -dot(nn, a);
    size_t in = 0;
    for (const auto &p : ps)
      if (std::fabs(dot(nn, p) + dd) < .01)
        in++;
    if (in > best) {
      best = in;
      bn = nn;
      bd = dd;
    }
  }
  if (best < 40 || best < ps.size() * .55)
    return false;
  std::vector<Point3> in;
  for (const auto &p : ps)
    if (std::fabs(dot(bn, p) + bd) < .01)
      in.push_back(p);
  if (!fit_plane_least_squares(in, &n, &d))
    return false;
  if (n[1] > 0) {
    for (auto &v : n)
      v = -v;
    d = -d;
  }
  double ss = 0;
  for (const auto &p : in) {
    double e = n[0] * p.x + n[1] * p.y + n[2] * p.z + d;
    ss += e * e;
  }
  rms = std::sqrt(ss / in.size());
  count = static_cast<int>(in.size());
  return rms < .01;
}
} // namespace
FindCluster select_find_cluster(const std::vector<Point3>& points,double radius,
                              double min_radius,double spacing_scale,int min_neighbors,double border_scale) {
  FindCluster result;
  if(points.empty() || radius<=0)return result;
  using Key=std::tuple<int,int,int>;
  auto key=[&](const Point3& p){return Key{static_cast<int>(std::floor(p.x/radius)),static_cast<int>(std::floor(p.y/radius)),static_cast<int>(std::floor(p.z/radius))};};
  std::map<Key,std::vector<size_t>> bins;
  auto populate=[&](){bins.clear();for(size_t i=0;i<points.size();i++)bins[key(points[i])].push_back(i);};
  populate();
  auto neighbors=[&](size_t index){
    std::vector<size_t> list;auto p=points[index];auto k=key(p);
    for(int dx=-1;dx<=1;dx++)for(int dy=-1;dy<=1;dy++)for(int dz=-1;dz<=1;dz++){
      auto it=bins.find(Key{std::get<0>(k)+dx,std::get<1>(k)+dy,std::get<2>(k)+dz});
      if(it==bins.end())continue;
      for(auto i:it->second){auto d=sub(points[i],p);if(dot(d,d)<=radius*radius)list.push_back(i);}
    }
    return list;
  };
  if(spacing_scale>0){
    std::vector<double> nearest;
    for(size_t i=0;i<points.size();i++){
      double best=radius*radius;
      for(auto j:neighbors(i))if(j!=i){auto d=sub(points[i],points[j]);best=std::min(best,dot(d,d));}
      nearest.push_back(std::sqrt(best));
    }
    result.spacing=median(nearest);
    radius=std::min(radius,std::max(min_radius,spacing_scale*result.spacing));populate();
  }
  result.radius=radius;
  std::vector<std::vector<size_t>> adjacent(points.size());std::vector<bool> core(points.size());
  for(size_t i=0;i<points.size();i++){adjacent[i]=neighbors(i);core[i]=static_cast<int>(adjacent[i].size())>=min_neighbors;}
  std::vector<int> labels(points.size(),-1);int count=0;
  // Only dense points extend connectivity. A sparse depth-edge chain cannot
  // join an object to the background; border samples attach without expanding.
  for(size_t seed=0;seed<points.size();seed++){
    if(!core[seed] || labels[seed]>=0)continue;
    std::vector<size_t> q{seed};labels[seed]=count;
    for(size_t cursor=0;cursor<q.size();cursor++)for(auto i:adjacent[q[cursor]])if(core[i]&&labels[i]<0){labels[i]=count;q.push_back(i);}
    count++;
  }
  if(!count)return result;
  radius*=border_scale;populate();
  for(size_t i=0;i<points.size();i++)if(!core[i]){
    double best=std::numeric_limits<double>::infinity();int label=-1;
    for(auto j:neighbors(i))if(core[j]){auto d=sub(points[i],points[j]);double distance=dot(d,d);if(distance<best){best=distance;label=labels[j];}}
    labels[i]=label;
  }
  std::vector<int> sizes(count,0);for(auto label:labels)if(label>=0)sizes[label]++;
  int selected=static_cast<int>(std::max_element(sizes.begin(),sizes.end())-sizes.begin());
  result.sizes=sizes;std::sort(result.sizes.begin(),result.sizes.end(),std::greater<int>());
  for(size_t i=0;i<points.size();i++)if(labels[i]==selected)result.points.push_back(points[i]);
  return result;
}
Status ObjectFinder::set_calibration(const cs30::Calibration &c) {
  if (!c.has_rgb)
    return Status::failure("标定缺少彩色外参");
  auto m = DepthCameraModel::create(c.depth, true);
  if (!m)
    return Status::failure(m.error());
  calibration_ = c;
  calibration_.rgb.width = 640;
  calibration_.rgb.height = 480;
  calibration_.rgb.fx *= 640. / 1920;
  calibration_.rgb.cx *= 640. / 1920;
  calibration_.rgb.fy *= 480. / 1080;
  calibration_.rgb.cy *= 480. / 1080;
  auto rgb = DepthCameraModel::create(calibration_.rgb, true);
  if (!rgb)
    return Status::failure(rgb.error());
  depth_model_ = std::move(m.value());
  rgb_model_ = std::move(rgb.value());
  return Status::success();
}
FindResult ObjectFinder::locate(const std::vector<uint16_t> &depth,
                                const uint8_t *rgba, size_t bytes, FindBox b,
                                const Config &config, double cell,
                                bool auto_fine, bool contact_only, int category, bool temporal) const {
  const auto& fp = config.find_params(category);
  FindResult o;
  if (!depth_model_ || depth.size() != 640 * 480 || bytes != 640 * 480 * 4) {
    o.reason = "缺少同帧图像或标定";
    return o;
  }
  if (!std::isfinite(cell) || cell < .01 || cell > .10 ||
      !std::isfinite(b.x0) || !std::isfinite(b.y0) || !std::isfinite(b.x1) ||
      !std::isfinite(b.y1) || b.x1 - b.x0 < 3 || b.y1 - b.y0 < 3) {
    o.reason = "目标框无效";
    return o;
  }
  b.x0 = std::clamp(b.x0, 0., 639.);
  b.x1 = std::clamp(b.x1, 0., 639.);
  b.y0 = std::clamp(b.y0, 0., 479.);
  b.y1 = std::clamp(b.y1, 0., 479.);
  const double pad = 40.;
  std::vector<Point3> support, all, boxed;
  std::vector<double> bg[3];
  // Fit a support annulus, excluding the entire detected object and 3px edge
  // guard.
  for (int y = std::max(0, static_cast<int>(b.y0 - pad));
       y <= std::min(479, static_cast<int>(b.y1 + pad)); y += 2)
    for (int x = std::max(0, static_cast<int>(b.x0 - pad));
         x <= std::min(639, static_cast<int>(b.x1 + pad)); x += 2) {
      if (x > b.x0 - 3 && x < b.x1 + 3 && y > b.y0 - 3 && y < b.y1 + 3)
        continue;
      for (int ch = 0; ch < 3; ch++)
        bg[ch].push_back(rgba[(y * 640 + x) * 4 + ch]);
    }
  const auto &m = *depth_model_;
  for (int y = 0; y < 480; y++)
    for (int x = 0; x < 640; x++) {
      size_t i = y * 640 + x;
      auto z = depth[i];
      if (z < 200 || z > 4500 || !m.pixel_valid(i))
        continue;
      Point3 p = backproject(m, i, z, config.depth.meaning);
      if (x % config.ground.sample_stride_px == 0 &&
          y % config.ground.sample_stride_px == 0)
        all.push_back(p);
      Point3 q = rgb_point(calibration_, p);
      if (q.z <= 0)
        continue;
      double u, v;
      project(calibration_.rgb, q, u, v);
      if (u >= b.x0 && u <= b.x1 && v >= b.y0 && v <= b.y1) boxed.push_back(p);
      if (u < b.x0 - pad || u > b.x1 + pad || v < b.y0 - pad || v > b.y1 + pad)
        continue;
      if (u > b.x0 - 3 && u < b.x1 + 3 && v > b.y0 - 3 && v < b.y1 + 3)
        continue;
      support.push_back(p);
    }
  std::array<double, 3> n{};
  double d = 0;
  if (!local_plane(support, n, d, o.plane_rms, o.support_points)) {
    o.reason = "目标周围支撑面不足";
    return o;
  }
  o.plane_normal=n; o.plane_offset=d;
  for (auto &v : bg)
    v.clear();
  for (const auto &p : support) {
    if (std::fabs(n[0] * p.x + n[1] * p.y + n[2] * p.z + d) > .018)
      continue;
    double u, v;
    project(calibration_.rgb, rgb_point(calibration_, p), u, v);
    int x = static_cast<int>(std::round(u)),
        y = static_cast<int>(std::round(v));
    if (x < 0 || x >= 640 || y < 0 || y >= 480)
      continue;
    for (int ch = 0; ch < 3; ch++)
      bg[ch].push_back(rgba[(y * 640 + x) * 4 + ch]);
  }
  GroundEstimate ground = fit_ground_plane(all, config.ground);
  o.ground_ok = ground.ok;
  // Without visible floor, the measured tabletop normal supplies camera tilt.
  // The horizontal origin is still the vertical projection of the depth camera.
  if (!ground.ok) {
    ground.ok = true;
    ground.normal = n;
    ground.height_m = 0;
  }
  auto gf = make_ground_frame(ground, config.depth.image_mirrored);
  if (std::fabs(gf.forward[2]) < .05) {
    o.reason = "相机朝向接近竖直";
    return o;
  }
  // RGB ray in depth coordinates: R^T (lambda*[x,y,1] - T).
  const auto &rm = *rgb_model_;
  const auto &R = calibration_.rgb_from_depth_rotation;
  const auto &T = calibration_.rgb_from_depth_translation;
  Point3 origin{-(R[0] * T[0] + R[3] * T[1] + R[6] * T[2]) / 1000,
                -(R[1] * T[0] + R[4] * T[1] + R[7] * T[2]) / 1000,
                -(R[2] * T[0] + R[5] * T[1] + R[8] * T[2]) / 1000};
  auto hit = [&](int x, int y, Point3 &out) {
    size_t i = y * 640 + x;
    if (!rm.pixel_valid(i))
      return false;
    double rx = rm.x(i), ry = rm.y(i);
    Point3 ray{R[0] * rx + R[3] * ry + R[6], R[1] * rx + R[4] * ry + R[7],
               R[2] * rx + R[5] * ry + R[8]};
    double den = n[0] * ray.x + n[1] * ray.y + n[2] * ray.z;
    if (std::fabs(den) < .05)
      return false;
    double t = -(n[0] * origin.x + n[1] * origin.y + n[2] * origin.z + d) / den;
    if (t < .15 || t > 5)
      return false;
    out = {origin.x + t * ray.x, origin.y + t * ray.y, origin.z + t * ray.z};
    return true;
  };
  std::vector<Point3> elevated;
  for(const auto& p:boxed){double h=n[0]*p.x+n[1]*p.y+n[2]*p.z+d;if(h>fp.HEIGHT_MIN_M && h<fp.HEIGHT_MAX_M)elevated.push_back(p);}
  auto cluster=select_find_cluster(elevated,fp.CLUSTER_MAX_RADIUS_M,fp.CLUSTER_MIN_RADIUS_M,fp.CLUSTER_SPACING_SCALE,static_cast<int>(fp.CLUSTER_MIN_NEIGHBORS),fp.CLUSTER_BORDER_SCALE);
  o.cluster_radius=cluster.radius;o.cluster_spacing=cluster.spacing;
  o.candidate_points=static_cast<int>(elevated.size());o.cluster_sizes=cluster.sizes;
  o.cluster_points=static_cast<int>(cluster.points.size());o.selected_points=cluster.points;
  std::vector<GroundPoint> cloud;
  for (const auto& p : cluster.points) {
    double height = n[0]*p.x+n[1]*p.y+n[2]*p.z+d;
    Point3 projected{p.x-height*n[0],p.y-height*n[1],p.z-height*n[2]};
    cloud.push_back(gf.to_ground(projected));
    o.max_height = std::max(o.max_height,height);
  }
  std::vector<GroundPoint> clean;
  const double rr = fp.NEIGHBOR_RADIUS_M*fp.NEIGHBOR_RADIUS_M;
  for (const auto& p : cloud) {
    int count=0;
    for (const auto& q : cloud) {
      double dx=p.x-q.x, dy=p.y-q.y;
      if (dx*dx+dy*dy <= rr) ++count;
      if (count >= fp.MIN_NEIGHBORS) break;
    }
    if (count >= fp.MIN_NEIGHBORS) clean.push_back(p);
  }
  o.depth_points = static_cast<int>(clean.size());
  if (clean.size() >= fp.MIN_POINTS) {
    o.fallback=false; o.target_pixels=o.depth_points;
    render_find_shape(o,clean,fp,auto_fine ? 0 : cell,!temporal || locked_points_.empty());
    o.ok=true;
    if (temporal) stabilize(o,fp,std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count());
    return o;
  }
  double bgc[3] = {median(bg[0]), median(bg[1]), median(bg[2])};
  // Colour contrast to support surface, connected components confined to target
  // box. No filled detection rectangle is sent to the handle.
  std::vector<uint8_t> mask(640 * 480, 0);
  std::vector<int> largest;
  for (int y = static_cast<int>(b.y0); y <= b.y1; y++)
    for (int x = static_cast<int>(b.x0); x <= b.x1; x++) {
      int i = y * 640 + x;
      double diff = 0;
      for (int c = 0; c < 3; c++) {
        double v = rgba[i * 4 + c] - bgc[c];
        diff += v * v;
      }
      if (diff > 45 * 45)
        mask[i] = 1;
    }
  for (int y = static_cast<int>(b.y0); y <= b.y1; y++)
    for (int x = static_cast<int>(b.x0); x <= b.x1; x++) {
      int i = y * 640 + x;
      if (mask[i] != 1)
        continue;
      std::vector<int> q{i};
      mask[i] = 2;
      for (size_t k = 0; k < q.size(); k++) {
        int at = q[k], xx = at % 640, yy = at / 640;
        const int ds[4] = {-1, 1, -640, 640};
        for (int off : ds) {
          int j = at + off;
          if (j < 0 || j >= 640 * 480)
            continue;
          int nx = j % 640, ny = j / 640;
          if (std::abs(nx - xx) + std::abs(ny - yy) != 1 || nx < b.x0 ||
              nx > b.x1 || ny < b.y0 || ny > b.y1 || mask[j] != 1)
            continue;
          mask[j] = 2;
          q.push_back(j);
        }
      }
      if (q.size() > largest.size())
        largest = std::move(q);
    }
  if (largest.size() < 12) {
    o.reason = "目标与支撑面轮廓未分开";
    return o;
  }
  // Upright vessels have no observable top-down thickness when TOF misses them.
  // Use their visible contact edge, not the tall silhouette's shadow on the
  // table. Surface objects (e.g. a banana lying on the table) use the full
  // silhouette.
  if (contact_only) {
    Point3 anchor;
    if (!hit(static_cast<int>((b.x0 + b.x1) / 2), static_cast<int>(b.y1),
             anchor)) {
      o.reason = "目标接触边界无深度";
      return o;
    }
    double u0, v0, u1, v1;
    project(calibration_.rgb, rgb_point(calibration_, anchor), u0, v0);
    Point3 above{anchor.x + .1 * n[0], anchor.y + .1 * n[1],
                 anchor.z + .1 * n[2]};
    project(calibration_.rgb, rgb_point(calibration_, above), u1, v1);
    double len = std::hypot(u1 - u0, v1 - v0);
    if (len < 1) {
      o.reason = "目标接触边界不可分";
      return o;
    }
    double ux = (u1 - u0) / len, uy = (v1 - v0) / len, lowest = 1e10;
    for (int i : largest)
      lowest = std::min(lowest, ux * (i % 640) + uy * (i / 640));
    largest.erase(std::remove_if(largest.begin(), largest.end(),
                                 [&](int i) {
                                   return ux * (i % 640) + uy * (i / 640) >
                                          lowest + 3.;
                                 }),
                  largest.end());
  }
  std::vector<GroundPoint> footprint;
  std::vector<double> xs, ys;
  for (int i : largest) {
    Point3 p;
    if (!hit(i % 640, i / 640, p))
      continue;
    auto g = gf.to_ground(p);
    footprint.push_back(g);
    xs.push_back(g.x);
    ys.push_back(g.y);
  }
  if (footprint.size() < 12) {
    o.reason = "目标射线未交于支撑面";
    return o;
  }
  o.footprint = footprint;
  o.target_pixels = static_cast<int>(footprint.size());
  o.x = median(xs);
  o.forward = median(ys);
  o.distance = std::hypot(o.x, o.forward);
  o.bearing = std::atan2(o.x, o.forward) * 180 / 3.141592653589793;
  auto xr = std::minmax_element(xs.begin(), xs.end()),
       yr = std::minmax_element(ys.begin(), ys.end());
  o.width = *xr.second - *xr.first;
  o.length = *yr.second - *yr.first;
  o.cell_m =
      auto_fine && o.width <= 9 * .025 && o.length <= 6 * .025 ? .025 : cell;
  o.near = o.distance <= .8 && std::fabs(o.x) <= .4 && o.forward > 0;
  // Target-centred window; rows far->near. Auto mode pins its origin to target
  // centre.
  const double x0 = auto_fine ? o.x - 4.5 * o.cell_m
                              : (std::round(o.x / o.cell_m) - 4.5) * o.cell_m;
  const double y0 = auto_fine
                        ? o.forward - 3 * o.cell_m
                        : (std::round(o.forward / o.cell_m) - 3) * o.cell_m;
  for (auto p : footprint) {
    int col = static_cast<int>(std::floor((p.x - x0) / o.cell_m)),
        row = 5 - static_cast<int>(std::floor((p.y - y0) / o.cell_m));
    if (col >= 0 && col < 9 && row >= 0 && row < 6)
      o.cells[row * 9 + col] = '1';
  }
  o.ok = true;
  if (temporal) stabilize(o,fp,std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count());
  return o;
}
void render_find_shape(FindResult& o, const std::vector<GroundPoint>& points,
                       const FindParams& fp, double requested_cell, bool raster) {
  if (points.empty()) return;
  o.footprint=points;
  double mx=0,my=0,xmin=1e10,xmax=-1e10,ymin=1e10,ymax=-1e10;
  for (auto p:points) {mx+=p.x;my+=p.y;xmin=std::min(xmin,p.x);xmax=std::max(xmax,p.x);ymin=std::min(ymin,p.y);ymax=std::max(ymax,p.y);}
  mx/=points.size(); my/=points.size();
  double xx=0,xy=0,yy=0;
  for(auto p:points){double x=p.x-mx,y=p.y-my;xx+=x*x;xy+=x*y;yy+=y*y;}
  double a=.5*std::atan2(2*xy,xx-yy),ca=std::cos(a),sa=std::sin(a);
  double amin=1e10,amax=-1e10,bmin=1e10,bmax=-1e10;
  for(auto p:points){double u=(p.x-mx)*ca+(p.y-my)*sa,v=-(p.x-mx)*sa+(p.y-my)*ca;amin=std::min(amin,u);amax=std::max(amax,u);bmin=std::min(bmin,v);bmax=std::max(bmax,v);}
  o.angle=a*180/3.141592653589793; o.ratio=(amax-amin)/std::max(1e-6,bmax-bmin);
  o.line=o.ratio>=fp.LINE_RATIO;
  o.x=(xmin+xmax)/2;o.forward=(ymin+ymax)/2;o.width=xmax-xmin;o.length=ymax-ymin;
  o.distance=std::hypot(o.x,o.forward);o.bearing=std::atan2(o.x,o.forward)*180/3.141592653589793;
  o.near=o.distance<=.8 && std::fabs(o.x)<=.4 && o.forward>0;
  o.cell_m=requested_cell>0 ? requested_cell :
    (o.width<=9*fp.FINE_CELL_M && o.length<=6*fp.FINE_CELL_M ? fp.FINE_CELL_M : fp.COARSE_CELL_M);
  o.cells=std::string(54,'0');
  if(!raster)return;
  auto grid=[&](GroundPoint p){return std::pair<int,int>{static_cast<int>(std::floor((p.x-o.x)/o.cell_m+4.5)),static_cast<int>(std::floor((o.forward-p.y)/o.cell_m+3))};};
  auto set=[&](int x,int y){if(x>=0&&x<9&&y>=0&&y<6)o.cells[y*9+x]='1';};
  if(o.line){
    // Match the retained prototype: a second local density pass before PCA
    // prevents sparse end points from bending the one-cell spine.
    std::vector<GroundPoint> line_points;
    for(auto p:points){int count=0;for(auto q:points){double x=p.x-q.x,y=p.y-q.y;if(x*x+y*y<=fp.NEIGHBOR_RADIUS_M*fp.NEIGHBOR_RADIUS_M)count++;}if(count>=fp.MIN_NEIGHBORS)line_points.push_back(p);}
    if(line_points.empty())line_points=points;
    mx=0;my=0;for(auto p:line_points){mx+=p.x;my+=p.y;}mx/=line_points.size();my/=line_points.size();
    xx=0;xy=0;yy=0;for(auto p:line_points){double x=p.x-mx,y=p.y-my;xx+=x*x;xy+=x*y;yy+=y*y;}
    a=.5*std::atan2(2*xy,xx-yy);ca=std::cos(a);sa=std::sin(a);
    // Fix the axial sign toward the camera; otherwise bin origins reverse.
    if(sa>0){ca=-ca;sa=-sa;}
    amin=1e10;amax=-1e10;for(auto p:line_points){double u=(p.x-mx)*ca+(p.y-my)*sa;amin=std::min(amin,u);amax=std::max(amax,u);}
    std::vector<GroundPoint> spine;
    for(double lo=amin;lo<amax;lo+=fp.LINE_BIN_M){
      std::vector<double> across;
      for(auto p:line_points){double u=(p.x-mx)*ca+(p.y-my)*sa;if(u>=lo&&u<lo+fp.LINE_BIN_M)across.push_back(-(p.x-mx)*sa+(p.y-my)*ca);}
      if(across.size()<3)continue;
      double v=median(across),u=lo+fp.LINE_BIN_M/2;
      spine.push_back({mx+ca*u-sa*v,my+sa*u+ca*v,0});
    }
    for(size_t i=1;i<spine.size();++i)for(int sample=0;sample<10;sample++){
      double t=sample/9.;auto p=spine[i-1],q=spine[i];
      auto g=grid({p.x+(q.x-p.x)*t,p.y+(q.y-p.y)*t,0});set(g.first,g.second);
    }
  }else{
    auto hull=points;
    std::sort(hull.begin(),hull.end(),[](const GroundPoint& p,const GroundPoint& q){return p.x<q.x || (p.x==q.x && p.y<q.y);});
    hull.erase(std::unique(hull.begin(),hull.end(),[](const GroundPoint& p,const GroundPoint& q){return p.x==q.x&&p.y==q.y;}),hull.end());
    auto turn=[](GroundPoint a,GroundPoint b,GroundPoint c){return (b.x-a.x)*(c.y-a.y)-(b.y-a.y)*(c.x-a.x);};
    std::vector<GroundPoint> boundary;
    for(auto p:hull){while(boundary.size()>=2 && turn(boundary[boundary.size()-2],boundary.back(),p)<=0)boundary.pop_back();boundary.push_back(p);}
    size_t lower=boundary.size();
    if(hull.size()>1)for(size_t i=hull.size()-1;i-->0;){auto p=hull[i];while(boundary.size()>lower && turn(boundary[boundary.size()-2],boundary.back(),p)<=0)boundary.pop_back();boundary.push_back(p);}
    if(boundary.size()>1)boundary.pop_back();
    if(boundary.size()>=3){
      // Fill cell centres inside the convex footprint, including the hidden
      // interior between visible surface samples; no observed-count test here.
      for(int row=0;row<6;row++)for(int col=0;col<9;col++){
        GroundPoint p{o.x+(col-4)*o.cell_m,o.forward+(2.5-row)*o.cell_m,0};bool inside=true;
        for(size_t i=0;i<boundary.size();i++)if(turn(boundary[i],boundary[(i+1)%boundary.size()],p)<-1e-12){inside=false;break;}
        if(inside)set(col,row);
      }
    }
    if(o.cells.find('1')==std::string::npos)for(auto p:boundary){auto g=grid(p);set(g.first,g.second);}

  }
}
void ObjectFinder::reset_shape() const {shape_frames_.clear();locked_points_.clear();angles_.clear();shape_time_=0;}
void ObjectFinder::stabilize(FindResult& o,const FindParams& fp,double now) const {
  if(!o.ok || o.footprint.empty())return;
  if(now-shape_time_>fp.HOLD_MS || std::hypot(o.x-shape_x_,o.forward-shape_y_)>fp.CENTER_JUMP_M) reset_shape();
  shape_time_=now;shape_x_=o.x;shape_y_=o.forward;
  bool redraw=false;
  if(locked_points_.empty()){
    auto current=o.footprint;
    for(auto& p:current){p.x-=o.x;p.y-=o.forward;}
    shape_frames_.push_back(std::move(current));
    if(shape_frames_.size()<fp.SHAPE_FRAMES){o.shape_ready=false;o.cells=std::string(54,'0');return;}
    for(const auto& frame:shape_frames_)locked_points_.insert(locked_points_.end(),frame.begin(),frame.end());
    render_find_shape(locked_shape_,locked_points_,fp);
    base_angle_=locked_shape_.angle;base_ratio_=locked_shape_.ratio;shown_angle_=base_angle_;locked_cell_m_=locked_shape_.cell_m;
    angles_.clear();redraw=true;
  }
  // Only axial orientation is updated after the first three aligned clouds.
  // Averaging doubled unit vectors handles the 180-degree PCA sign ambiguity.
  angles_.push_back(o.angle);while(angles_.size()>fp.ANGLE_FRAMES)angles_.erase(angles_.begin());
  double cs=0,sn=0;for(double a:angles_){cs+=std::cos(a*3.141592653589793/90);sn+=std::sin(a*3.141592653589793/90);}
  double average=std::atan2(sn,cs)*90/3.141592653589793;
  double delta=std::remainder(average-shown_angle_,180.);
  if(base_ratio_>=fp.ROTATE_RATIO && angles_.size()>=fp.ANGLE_FRAMES && std::fabs(delta)>=fp.ANGLE_DEG){shown_angle_=average;redraw=true;}
  if(redraw){
    double angle=base_ratio_>=fp.ROTATE_RATIO ? std::remainder(shown_angle_-base_angle_,180.)*3.141592653589793/180 : 0;
    std::vector<GroundPoint> moved;
    for(auto p:locked_points_)moved.push_back({p.x*std::cos(angle)-p.y*std::sin(angle),p.x*std::sin(angle)+p.y*std::cos(angle),0});
    render_find_shape(locked_shape_,moved,fp,locked_cell_m_);
  }
  o.cells=locked_shape_.cells;o.cell_m=locked_shape_.cell_m;
  o.width=locked_shape_.width;o.length=locked_shape_.length;o.line=locked_shape_.line;
  o.angle=shown_angle_;o.ratio=base_ratio_;
}
std::string find_json(const FindResult &r, bool include_points) {
  char b[1000];
  std::snprintf(
      b, sizeof(b),
      "{\"ok\":%s,\"reason\":\"%s\",\"x\":%.6f,\"forward\":%.6f,\"distance\":%."
      "6f,\"bearing\":%.3f,\"near\":%s,\"cell_m\":%.3f,\"plane_rms\":%.6f,"
      "\"support_points\":%d,\"target_pixels\":%d,\"ground_ok\":%s,\"width\":%."
      "6f,\"length\":%.6f,\"cells\":\"%s\"}",
      r.ok ? "true" : "false", r.reason.c_str(), r.x, r.forward, r.distance,
      r.bearing, r.near ? "true" : "false", r.cell_m, r.plane_rms,
      r.support_points, r.target_pixels, r.ground_ok ? "true" : "false",
      r.width, r.length, r.cells.c_str());
  std::string json(b); json.pop_back();
  std::ostringstream extra;
  extra << ",\"depth_points\":" << r.depth_points << ",\"fallback\":" << (r.fallback?"true":"false")
        << ",\"cluster_radius\":" << r.cluster_radius << ",\"cluster_spacing\":" << r.cluster_spacing << ",\"candidate_points\":" << r.candidate_points << ",\"cluster_points\":" << r.cluster_points << ",\"shape_ready\":" << (r.shape_ready?"true":"false") << ",\"line\":" << (r.line?"true":"false") << ",\"ratio\":" << r.ratio
        << ",\"angle\":" << r.angle << ",\"max_height\":" << r.max_height << "}";
  std::string tail=extra.str();
  if(include_points){
    tail.pop_back();std::ostringstream points;
    points.precision(12);
    points<<",\"plane_normal\":["<<r.plane_normal[0]<<","<<r.plane_normal[1]<<","<<r.plane_normal[2]<<"],\"plane_offset\":"<<r.plane_offset<<",\"points\":[";
    for(size_t i=0;i<r.footprint.size();i++){if(i)points<<",";points<<"["<<r.footprint[i].x<<","<<r.footprint[i].y<<"]";}
    points<<"],\"cluster_sizes\":[";for(size_t i=0;i<r.cluster_sizes.size();i++){if(i)points<<",";points<<r.cluster_sizes[i];}
    points<<"],\"selected_points_3d\":[";for(size_t i=0;i<r.selected_points.size();i++){if(i)points<<",";auto p=r.selected_points[i];points<<"["<<p.x<<","<<p.y<<","<<p.z<<"]";}
    tail+=points.str()+"]}";
  }
  return json+tail;
}
} // namespace lingtouch
