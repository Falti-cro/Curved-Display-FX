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

inline bool fit_boundary(const std::vector<Vec2> &points, CubicBezier &curve) {
 if(points.size()<2) return false;
 curve.p0=points.front(); curve.p3=points.back();
 double a=0,b=0,c=0; Vec2 r1{},r2{};
 std::vector<double> lengths(points.size(),0.0);
 for(size_t i=1;i<points.size();++i) lengths[i]=lengths[i-1]+distance(points[i-1],points[i]);
 const double total=lengths.back(); if(total<1e-9) return false;
 for(size_t i=1;i+1<points.size();++i) {
  const double t=lengths[i]/total,q=1.0-t,x=3*q*q*t,y=3*q*t*t;
  const Vec2 residual=points[i]-curve.p0*(q*q*q)-curve.p3*(t*t*t);
  a+=x*x;b+=x*y;c+=y*y;r1=r1+residual*x;r2=r2+residual*y;
 }
 const double det=a*c-b*b;
 if(std::abs(det)<1e-12){curve.p1=curve.p0+(curve.p3-curve.p0)*(1.0/3.0);curve.p2=curve.p0+(curve.p3-curve.p0)*(2.0/3.0);}
 else {curve.p1=(r1*c-r2*b)*(1.0/det);curve.p2=(r2*a-r1*b)*(1.0/det);}
 return finite(curve.p1)&&finite(curve.p2);
}
inline bool surface_from_contour(const std::vector<Vec2> &contour, Surface &surface) {
 const size_t n=contour.size();if(n<8||n>512)return false;
 double minX=contour[0].x,minY=contour[0].y,maxX=minX,maxY=minY;
 for(const auto&p:contour){if(!finite(p))return false;minX=std::min(minX,p.x);minY=std::min(minY,p.y);maxX=std::max(maxX,p.x);maxY=std::max(maxY,p.y);}
 if(maxX-minX<1e-6||maxY-minY<1e-6)return false;
 size_t corners[4]={}; // top-left, top-right, bottom-right, bottom-left
 for(int k=0;k<4;++k){double best=-1e30;for(size_t i=0;i<n;++i){bool used=false;for(int j=0;j<k;++j)if(corners[j]==i)used=true;if(used)continue;
  double x=(contour[i].x-minX)/(maxX-minX),y=(contour[i].y-minY)/(maxY-minY);
  double score=k==0?-(x+y):k==1?x-y:k==2?x+y:-x+y;if(score>best){best=score;corners[k]=i;}}}
 size_t forward=0;for(int k=0;k<4;++k)forward+=(corners[(k+1)%4]+n-corners[k])%n;
 const int dir=forward==n?1:-1;
 auto segment=[&](size_t from,size_t to,int step,std::vector<Vec2>&out){out.clear();size_t i=from;out.push_back(contour[i]);for(size_t g=0;g<n&&i!=to;++g){i=step>0?(i+1)%n:(i+n-1)%n;out.push_back(contour[i]);}return i==to&&out.size()>=2;};
 std::vector<Vec2> top,right,bottom,left;
 if(!segment(corners[0],corners[1],dir,top)||!segment(corners[1],corners[2],dir,right)||!segment(corners[3],corners[2],-dir,bottom)||!segment(corners[0],corners[3],-dir,left))return false;
 return fit_boundary(top,surface.top)&&fit_boundary(right,surface.right)&&fit_boundary(bottom,surface.bottom)&&fit_boundary(left,surface.left)&&valid(surface);
}

} // namespace curved_display::geometry
