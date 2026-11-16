// Offline evaluator bridge: use exactly the app's native geometry, not a Python
// reimplementation.
#include "lingtouch/find.h"
#include <fstream>
#include <iostream>
#include <iterator>
#include <cmath>
using namespace lingtouch;
std::vector<uint8_t> read(const char *p) {
  std::ifstream f(p, std::ios::binary);
  return {(std::istreambuf_iterator<char>(f)), {}};
}
int main(int argc, char **argv) {
  if(argc==2 && std::string(argv[1])=="--shape-tests") {
    auto config=default_config();if(!config)return 3;
    const auto& fp=config.value().find;
    std::vector<GroundPoint> strip,circle;
    for(int i=-70;i<=70;i++)for(int j=-8;j<=8;j++)strip.push_back({i*.001,.6+j*.001,0});
    for(int i=-35;i<=35;i++)for(int j=-35;j<=35;j++)if(i*i+j*j<=35*35)circle.push_back({i*.001,.6+j*.001,0});
    FindResult line,filled;render_find_shape(line,strip,fp);render_find_shape(filled,circle,fp);
    if(!line.line || filled.line || filled.ratio>=fp.ROTATE_RATIO || line.cells.find('1')==std::string::npos)return 4;
    for(int row=0;row<6;row++){int n=0;for(int col=0;col<9;col++)n+=line.cells[row*9+col]=='1';if(n && n!=6 && n!=7)return 5;}
    ObjectFinder tracker;std::string locked;
    for(int frame=0;frame<20;frame++){
      auto pts=circle;double angle=(frame%2?1:-1)*.13;
      for(auto& p:pts){double x=p.x,y=p.y-.6;p.x=x*std::cos(angle)-y*std::sin(angle);p.y=.6+x*std::sin(angle)+y*std::cos(angle);}
      FindResult r;r.ok=true;render_find_shape(r,pts,fp);tracker.stabilize(r,fp,100+frame*30);
      if(frame==2)locked=r.cells;
      if(frame>2 && r.cells!=locked)return 6;
    }
    ObjectFinder rotating;
    std::string reference;
    auto tracked=[&](double angle,double x,double time){auto pts=strip;for(auto& p:pts){double px=p.x,py=p.y-.6;p.x=x+px*std::cos(angle)-py*std::sin(angle);p.y=.6+px*std::sin(angle)+py*std::cos(angle);}FindResult r;r.ok=true;render_find_shape(r,pts,fp);rotating.stabilize(r,fp,time);return r;};
    for(int i=0;i<3;i++){auto r=tracked(0,0,100+i*30);if(r.shape_ready!=(i==2))return 7;if(i==2)reference=r.cells;}
    for(int i=0;i<3;i++){auto r=tracked(.1,0,200+i*30);if(r.cells!=reference)return 8;}
    auto changed=tracked(.6,0,350);changed=tracked(.6,0,380);changed=tracked(.6,0,410);
    if(changed.cells==reference)return 9;
    if(tracked(.6,.06,440).shape_ready)return 10;
    rotating.reset_shape();for(int i=0;i<3;i++)tracked(0,0,500+i*30);
    if(tracked(0,0,2000).shape_ready)return 11;
    std::vector<Point3> layers;
    for(int i=0;i<12;i++)for(int j=0;j<12;j++)layers.push_back({i*.002,0,1+j*.002});
    for(int i=0;i<6;i++)for(int j=0;j<6;j++)layers.push_back({i*.002,.01,.37+j*.002});
    for(int i=0;i<5;i++)for(int j=0;j<5;j++)layers.push_back({i*.002,.01,1.3+j*.002});
    auto selected=select_find_cluster(layers,fp.CLUSTER_MAX_RADIUS_M,fp.CLUSTER_MIN_RADIUS_M,fp.CLUSTER_SPACING_SCALE,static_cast<int>(fp.CLUSTER_MIN_NEIGHBORS));
    if(selected.points.size()!=144 || selected.sizes.size()!=3)return 12;
    auto bridged=layers;for(double z=1.027;z<1.3;z+=.0054)bridged.push_back({.01,0,z});
    auto bridge_cluster=select_find_cluster(bridged,fp.CLUSTER_MAX_RADIUS_M,fp.CLUSTER_MIN_RADIUS_M,fp.CLUSTER_SPACING_SCALE,static_cast<int>(fp.CLUSTER_MIN_NEIGHBORS));
    if(bridge_cluster.points.size()<144 || bridge_cluster.points.size()>160)return 19;
    for(auto p:bridge_cluster.points)if(p.z>1.05)return 20;
    std::vector<GroundPoint> projected;for(auto p:selected.points){if(p.z<1 || p.z>1.023)return 13;projected.push_back({p.x,p.z,0});}
    FindResult layer_result;render_find_shape(layer_result,projected,fp);
    if(layer_result.near || layer_result.distance<.99 || layer_result.distance>1.03)return 14;
    std::vector<GroundPoint> u;
    for(int i=0;i<=80;i++){u.push_back({-.04,.57+i*.001,0});u.push_back({.04,.57+i*.001,0});u.push_back({-.04+i*.001,.57,0});}
    FindResult solid_u;render_find_shape(solid_u,u,fp);
    if(solid_u.line || solid_u.cells[2*9+4]!='1' || solid_u.cells[3*9+4]!='1')return 15;
    ObjectFinder cell_tracker;double fine=0,coarse=0,raw_cell=0;
    auto cell_frame=[&](double angle,double time){std::vector<GroundPoint> p;for(int i=-100;i<=100;i++)for(int j=-12;j<=12;j++)p.push_back({i*.001*std::cos(angle)-j*.001*std::sin(angle),.6+i*.001*std::sin(angle)+j*.001*std::cos(angle),0});FindResult r;r.ok=true;render_find_shape(r,p,fp);raw_cell=r.cell_m;cell_tracker.stabilize(r,fp,time);return r;};
    for(int i=0;i<3;i++)fine=cell_frame(0,100+i*30).cell_m;
    for(int i=0;i<3;i++){auto r=cell_frame(1.05,200+i*30);if(r.cell_m!=fine)return 16;}
    if(raw_cell!=fp.COARSE_CELL_M || fine!=fp.FINE_CELL_M)return 17;
    for(int i=0;i<3;i++)coarse=cell_frame(1.05,2000+i*30).cell_m;
    if(coarse!=fp.COARSE_CELL_M)return 18;
    std::cout<<"{\"long_strip\":"<<find_json(line)<<",\"circle\":"<<find_json(filled)<<",\"sparse_bridge_separated\":true,\"circle_noise_frames\":20,\"layer_selection\":"<<find_json(layer_result)<<",\"convex_u\":"<<find_json(solid_u)<<",\"locked_cell_m\":"<<fine<<",\"reset_cell_m\":"<<coarse<<"}"<<std::endl;
    return 0;
  }
  if (argc != 11 && argc != 12) {
    std::cerr << "calibration depth rgba x0 y0 x1 y1 cell auto contact_only\n";
    return 2;
  }
  auto c = read(argv[1]), raw = read(argv[2]), rgba = read(argv[3]);
  auto cal = cs30::decode_calibration(c.data(), c.size());
  if (!cal) {
    std::cerr << cal.error();
    return 2;
  }
  ObjectFinder finder;
  auto status = finder.set_calibration(cal.value());
  if (!status) {
    std::cerr << status.message;
    return 2;
  }
  if (raw.size() != 640 * 480 * 2) {
    std::cerr << "bad depth size";
    return 2;
  }
  std::vector<uint16_t> depth(raw.size() / 2);
  for (size_t i = 0; i < depth.size(); i++)
    depth[i] = raw[2 * i] | (raw[2 * i + 1] << 8);
  auto config = default_config();
  if (!config) {
    std::cerr << config.error();
    return 2;
  }
  auto r = finder.locate(depth, rgba.data(), rgba.size(),
                         {std::stod(argv[4]), std::stod(argv[5]),
                          std::stod(argv[6]), std::stod(argv[7])},
                         config.value(), std::stod(argv[8]),
                         std::stoi(argv[9]) != 0, std::stoi(argv[10]) != 0, argc==12 ? std::stoi(argv[11]) : -1);
  std::cout << find_json(r,true) << std::endl;
  return 0;
}
