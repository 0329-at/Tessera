#include <tessera/tessera.hpp>
#include <tessera/legacy.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace {
using namespace std::literals;
using clock_type = std::chrono::steady_clock;
volatile std::uint64_t sink_value = 0;
template <std::size_t N, bool Dense> consteval auto int_keys() {
    std::array<std::uint64_t, N> a{};
    for (std::size_t i=0;i<N;++i) a[i]=Dense ? i : (0x9e3779b97f4a7c15ULL*(i+17));
    return a;
}
template <std::size_t N, std::size_t L> consteval auto str_storage() {
    std::array<std::array<char,L>,N> a{}; constexpr char hex[]="0123456789abcdef";
    for(std::size_t i=0;i<N;++i) { for(std::size_t j=0;j<L;++j) a[i][j]=char('a'+((j*7+i*11)%26));
        for(std::size_t j=0;j<4;++j) a[i][L-4+j]=hex[(i>>((3-j)*4))&15]; } return a;
}
template <std::size_t N,std::size_t L> inline constexpr auto storage=str_storage<N,L>();
template <std::size_t N,bool D> inline constexpr auto integer_keys=int_keys<N,D>();
template <std::size_t N,std::size_t L> consteval auto str_keys(){ std::array<std::string_view,N> a{}; for(std::size_t i=0;i<N;++i)a[i]={storage<N,L>[i].data(),L}; return a; }
template <std::size_t N,std::size_t L> inline constexpr auto string_keys=str_keys<N,L>();
enum class hitmode { hit, miss_first, miss_last, mixed };
constexpr std::string_view mode_text(hitmode m){switch(m){case hitmode::hit:return "hit";case hitmode::miss_first:return "miss_first";case hitmode::miss_last:return "miss_last";case hitmode::mixed:return "mixed50";}return "?";}
struct query { std::uint64_t integer{}; std::string text; };
template<class Map, class Key>
__attribute__((noinline)) std::uint64_t opaque_find(const Map& map, const Key& key, std::size_t n) {
    asm volatile("" : : "g"(&map) : "memory");
    const auto it = map.find(key);
    return it == map.end() ? n : it->second;
}
template<class K,std::size_t N,const auto& Keys>
void run(std::string_view label,std::size_t batch,std::size_t reps,bool dep,hitmode hm,std::size_t keybytes){
    using E=std::pair<K,std::uint32_t>;
    constexpr auto oldmap=tessera::make_phastr_map([]{std::array<E,N>a{};for(std::size_t i=0;i<N;++i)a[i]={Keys[i],std::uint32_t(i)};return a;}());
    constexpr auto newmap=tessera::make_map([]{std::array<E,N>a{};for(std::size_t i=0;i<N;++i)a[i]={Keys[i],std::uint32_t(i)};return a;}());
    std::unordered_map<K,std::uint32_t> um; um.reserve(N*2); std::vector<E> sv;
    for(std::size_t i=0;i<N;++i){um.emplace(Keys[i],std::uint32_t(i));sv.emplace_back(Keys[i],std::uint32_t(i));}
    std::sort(sv.begin(),sv.end(),[](const E&a,const E&b){return a.first<b.first;});
    std::vector<query> qs(batch); std::uint64_t rng=0x7f4a7c159e3779b9ULL;
    auto next=[&]{rng^=rng<<13;rng^=rng>>7;rng^=rng<<17;return rng;};
    for(std::size_t i=0;i<batch;++i){auto& q=qs[i];auto s=next()%N;bool h=hm==hitmode::hit||(hm==hitmode::mixed&&!(i&1));
        if constexpr(std::same_as<K,std::string_view>){q.text=std::string(Keys[s]);if(!h){if(hm==hitmode::miss_last)q.text.back()=q.text.back()=='z'?'y':'z';else q.text[0]=q.text[0]=='z'?'y':'z';}}
        else q.integer=h?Keys[s]:(Keys[s]^(hm==hitmode::miss_last?0x100000000ULL:0x8000000000000000ULL)); }
    auto lookup=[&](std::size_t impl,const query&q)->std::uint64_t{
      if constexpr(std::same_as<K,std::string_view>){std::string_view k=q.text;
        if(impl==0){auto x=newmap.find(k);return x==newmap.end()?N:x->second;} if(impl==1){auto x=oldmap.find(k);return x==oldmap.end()?N:x->second;}
        if(impl==2) { return opaque_find(newmap,k,N); }
        if(impl==3) { return opaque_find(oldmap,k,N); }
        if(impl==4){auto x=um.find(k);return x==um.end()?N:x->second;} auto x=std::lower_bound(sv.begin(),sv.end(),k,[](const E&e,std::string_view v){return e.first<v;});return x==sv.end()||x->first!=k?N:x->second;
      }else{auto k=q.integer;if(impl==0){auto x=newmap.find(k);return x==newmap.end()?N:x->second;}if(impl==1){auto x=oldmap.find(k);return x==oldmap.end()?N:x->second;}
        if(impl==2) { return opaque_find(newmap,k,N); }
        if(impl==3) { return opaque_find(oldmap,k,N); }
        if(impl==4){auto x=um.find(k);return x==um.end()?N:x->second;}auto x=std::lower_bound(sv.begin(),sv.end(),k,[](const E&e,K v){return e.first<v;});return x==sv.end()||x->first!=k?N:x->second;} };
    auto measure=[&](std::size_t impl){std::uint64_t sum=0;std::size_t idx=0;auto body=[&]{if(dep){idx=0;for(std::size_t i=0;i<batch;++i){auto id=lookup(impl,qs[idx]);sum=sum*0x9e3779b185ebca87ULL+(id+1);idx=(idx*17+id+i+1)%batch;}}else for(const auto&q:qs)sum+=lookup(impl,q)+1;};
        body();auto t=clock_type::now();body();double ns=std::chrono::duration<double,std::nano>(clock_type::now()-t).count()/batch;sink_value=sum;return std::pair{ns,sum};};
    struct meta{std::string_view name,backend;std::size_t md,sz,att;}; auto rr=newmap.report();
    std::array<meta,6> ms{{{"stl_visible",tessera::backend_name(rr.algorithm),rr.metadata_bytes,sizeof(newmap),rr.search_attempts},{"legacy_visible","phastr",oldmap.metadata_bytes,sizeof(oldmap),0},{"stl_opaque",tessera::backend_name(rr.algorithm),rr.metadata_bytes,sizeof(newmap),rr.search_attempts},{"legacy_opaque","phastr",oldmap.metadata_bytes,sizeof(oldmap),0},{"unordered_map","std",0,sizeof(um),0},{"sorted_vector","binary_search",0,sizeof(sv),0}}};
    std::array<std::uint64_t,6> checks{};for(std::size_t j=0;j<6;++j)checks[j]=measure(j).second;
    for(std::size_t j=1;j<6;++j)if(checks[j]!=checks[0]){std::cerr<<"cross-implementation checksum mismatch "<<label<<" N="<<N<<'\n';std::exit(4);}
    std::array<std::vector<double>,6> samples;
    for(auto& v:samples)v.reserve(reps);
    for(std::size_t r=0;r<reps;++r)for(std::size_t j=0;j<6;++j){auto impl=(j+r)%6;auto [ns,sum]=measure(impl);if(sum!=checks[impl])std::exit(3);samples[impl].push_back(ns);
      std::cout<<label<<','<<N<<','<<keybytes<<','<<mode_text(hm)<<','<<(dep?"dependent":"independent")<<','<<ms[impl].name<<','<<r<<','<<std::setprecision(10)<<ns<<','<<sum<<','<<ms[impl].md<<','<<ms[impl].sz<<','<<ms[impl].backend<<','<<ms[impl].att<<'\n';}
    for(std::size_t impl=0;impl<6;++impl){auto values=samples[impl];std::sort(values.begin(),values.end());auto emit=[&](std::string_view tag,double ns){std::cout<<label<<','<<N<<','<<keybytes<<','<<mode_text(hm)<<','<<(dep?"dependent":"independent")<<','<<ms[impl].name<<','<<tag<<','<<std::setprecision(10)<<ns<<','<<checks[impl]<<','<<ms[impl].md<<','<<ms[impl].sz<<','<<ms[impl].backend<<','<<ms[impl].att<<'\n';};emit("min",values.front());emit("median",values[values.size()/2]);emit("max",values.back());}
}
template<std::size_t N,bool D>void ints(std::size_t b,std::size_t r){for(auto m:{hitmode::hit,hitmode::miss_first,hitmode::miss_last,hitmode::mixed})for(bool d:{false,true})run<std::uint64_t,N,integer_keys<N,D>>(D?"int_dense":"int_sparse",b,r,d,m,8);}
template<std::size_t N,std::size_t L>void strings(std::size_t b,std::size_t r){for(auto m:{hitmode::hit,hitmode::miss_first,hitmode::miss_last,hitmode::mixed})for(bool d:{false,true})run<std::string_view,N,string_keys<N,L>>("string",b,r,d,m,L);}
}
 int main(int argc,char**argv){auto batch=argc>1?std::strtoull(argv[1],nullptr,10):200000;auto reps=argc>2?std::strtoull(argv[2],nullptr,10):5;if(!batch||reps<5)return 1;
 std::cout<<"case,N,key_bytes,hit_mode,dependency,impl,repeat,ns_per_query,checksum,metadata_bytes,sizeof_map,backend,attempts\n";
 ints<8,true>(batch,reps);ints<128,true>(batch,reps);ints<512,true>(batch,reps);ints<8,false>(batch,reps);ints<128,false>(batch,reps);ints<512,false>(batch,reps);
 strings<8,8>(batch,reps);strings<128,8>(batch,reps);strings<512,8>(batch,reps);strings<8,64>(batch,reps);strings<128,64>(batch,reps);strings<8,256>(batch,reps);strings<128,256>(batch,reps);
}
