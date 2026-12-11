#pragma once
#include <algorithm>
#include <cmath>
#include <vector>
namespace curved_display::geometry {
struct Vec2 { double x=0.0, y=0.0; };
inline Vec2 operator+(Vec2 a, Vec2 b){return {a.x+b.x,a.y+b.y};}
inline Vec2 operator-(Vec2 a, Vec2 b){return {a.x-b.x,a.y-b.y};}
inline Vec2 operator*(Vec2 p,double s){return {p.x*s,p.y*s};}
inline Vec2 operator*(double s,Vec2 p){return p*s;}
inline bool finite(Vec2 p){return std::isfinite(p.x)&&std::isfinite(p.y);}
inline double distance(Vec2 a,Vec2 b){return std::hypot(a.x-b.x,a.y-b.y);}
struct CubicBezier {
 Vec2 p0,p1,p2,p3;
 Vec2 evaluate(double t) const {
  t=std::clamp(t,0.0,1.0); const double s=1.0-t;
  return p0*(s*s*s)+p1*(3*s*s*t)+p2*(3*s*t*t)+p3*(t*t*t);
 }
};
struct Surface { CubicBezier top,right,bottom,left; };
inline Surface flat_rectangle(){
 return {
  {{0,0},{1.0/3.0,0},{2.0/3.0,0},{1,0}},
  {{1,0},{1,1.0/3.0},{1,2.0/3.0},{1,1}},
  {{0,1},{1.0/3.0,1},{2.0/3.0,1},{1,1}},
  {{0,0},{0,1.0/3.0},{0,2.0/3.0},{0,1}}
 };
}
inline bool valid(const Surface &s,double eps=1.0e-8){
 const Vec2 p[]={s.top.p0,s.top.p1,s.top.p2,s.top.p3,s.right.p0,s.right.p1,s.right.p2,s.right.p3,
                 s.bottom.p0,s.bottom.p1,s.bottom.p2,s.bottom.p3,s.left.p0,s.left.p1,s.left.p2,s.left.p3};
 for(const Vec2 q:p) if(!finite(q)) return false;
 return distance(s.top.p0,s.left.p0)<=eps && distance(s.top.p3,s.right.p0)<=eps
     && distance(s.bottom.p3,s.right.p3)<=eps && distance(s.bottom.p0,s.left.p3)<=eps;
}
inline bool evaluate(const Surface &s,double u,double v,Vec2 &out){
 if(!valid(s)) return false;
 u=std::clamp(u,0.0,1.0); v=std::clamp(v,0.0,1.0);
 const Vec2 horizontal=s.top.evaluate(u)*(1-v)+s.bottom.evaluate(u)*v;
 const Vec2 vertical=s.left.evaluate(v)*(1-u)+s.right.evaluate(v)*u;
 const Vec2 bilinear=s.top.p0*((1-u)*(1-v))+s.top.p3*(u*(1-v))
                    +s.bottom.p0*((1-u)*v)+s.bottom.p3*(u*v);
 out=horizontal+vertical-bilinear;
 return finite(out);
}

inline double polygon_area(const std::vector<Vec2> &p){
 double a=0;for(size_t i=0;i<p.size();++i){const auto &q=p[i],&r=p[(i+1)%p.size()];a+=q.x*r.y-r.x*q.y;}return a*0.5;
}
inline double cross(Vec2 a,Vec2 b,Vec2 c){return (b.x-a.x)*(c.y-a.y)-(b.y-a.y)*(c.x-a.x);}
inline bool inside_triangle(Vec2 p,Vec2 a,Vec2 b,Vec2 c,double sign){
 const double e=1e-10;return sign*cross(a,b,p)>=-e&&sign*cross(b,c,p)>=-e&&sign*cross(c,a,p)>=-e;
}
// Ear clipping preserves the traced contour, including concave boundaries.
inline bool triangulate(const std::vector<Vec2> &p,std::vector<unsigned> &indices){
 indices.clear();if(p.size()<3||p.size()>512)return false;
 const double area=polygon_area(p);if(std::abs(area)<1e-9)return false;const double sign=area>0?1.0:-1.0;
 std::vector<unsigned> ring(p.size());for(unsigned i=0;i<ring.size();++i)ring[i]=i;
 size_t guard=0;while(ring.size()>3&&guard++<p.size()*p.size()){
  bool cut=false;
  for(size_t i=0;i<ring.size();++i){unsigned ia=ring[(i+ring.size()-1)%ring.size()],ib=ring[i],ic=ring[(i+1)%ring.size()];
   if(sign*cross(p[ia],p[ib],p[ic])<=1e-10)continue;
   bool contains=false;for(unsigned q:ring){if(q==ia||q==ib||q==ic)continue;if(inside_triangle(p[q],p[ia],p[ib],p[ic],sign)){contains=true;break;}}
   if(contains)continue;indices.insert(indices.end(),{ia,ib,ic});ring.erase(ring.begin()+i);cut=true;break;
  }
  if(!cut)return false;
 }
 if(ring.size()==3)indices.insert(indices.end(),ring.begin(),ring.end());
 return indices.size()==(p.size()-2)*3;
}
} // namespace curved_display::geometry
