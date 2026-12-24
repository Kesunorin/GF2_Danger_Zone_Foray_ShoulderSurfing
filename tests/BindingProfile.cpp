#define main originalDynamicFixtures
#include "DynamicBindings.cpp"
#undef main
#include <map>
namespace {
using Bytes = std::vector<unsigned char>;
void word(Bytes &b, uint32_t n) { for (unsigned i{}; i < 4; ++i) b.push_back(static_cast<unsigned char>(n >> (i * 8))); }
void text(Bytes &b, const char *s) { word(b, uint32_t(std::strlen(s))); b.insert(b.end(), s, s + std::strlen(s)); }
Bytes compiledProfile(bool duplicateType = false, bool duplicateField = false, bool duplicateMethod = false) {
    Bytes b{'G','F','2','B','I','N','D','1'}; word(b, 1); word(b, 77); word(b, 555); word(b, 0);
    text(b, BindingProfile::baselineIdentity); text(b, BindingProfile::baselineIdentity);
    word(b, uint32_t(std::size(migrationTypes))); word(b, uint32_t(std::size(migrationFields))); word(b, uint32_t(std::size(migrationMethods)));
    for (size_t i{}; i<std::size(migrationTypes); ++i) { const auto &t=migrationTypes[duplicateType&&i==1?0:i]; text(b,t.name); text(b,t.target); text(b,t.image); text(b,t.shape); }
    for (size_t i{}; i<std::size(migrationFields); ++i) { const auto &f=migrationFields[duplicateField&&i==1?0:i]; text(b,f.owner); text(b,f.name); text(b,f.target); text(b,f.type); word(b,f.flags); word(b,f.offset); }
    for (size_t i{}; i<std::size(migrationMethods); ++i) { const auto &m=migrationMethods[duplicateMethod&&i==1?0:i]; text(b,m.owner); text(b,m.name); text(b,m.target); text(b,m.result); text(b,m.params); word(b,m.flags); }
    return b;
}
Bytes readFile(const std::filesystem::path &p) {
    std::ifstream f(p,std::ios::binary); assert(f); return Bytes(std::istreambuf_iterator<char>(f),{});
}
struct Reader {
    Bytes b; size_t cursor{};
    uint32_t word() { assert(cursor+4<=b.size()); uint32_t n{}; std::memcpy(&n,b.data()+cursor,4); cursor+=4; return n; }
    std::string text() { auto n=word(); assert(n<=b.size()-cursor); std::string s(reinterpret_cast<const char *>(b.data()+cursor),n); cursor+=n; return s; }
};
struct SavedClass { ClassFixture fixture; std::string image,parent; int size{}; };
std::vector<SavedClass> saved;
Obj imageTokens[]={reinterpret_cast<Obj>(0x100),reinterpret_cast<Obj>(0x200)};
Obj assemblyTokens[]={reinterpret_cast<Obj>(0x300),reinterpret_cast<Obj>(0x400)};
Obj *savedAssemblies(Obj,size_t *n){*n=2;return assemblyTokens;}
Obj savedImage(Obj a){return a==assemblyTokens[0]?imageTokens[0]:imageTokens[1];}
const char *savedImageName(Obj a){return a==imageTokens[0]?"Assembly-CSharp.dll":"StaticTable.dll";}
Class savedClassFromName(Obj image,const char *ns,const char *name){
    for(auto &c:saved)if(c.image==savedImageName(image)&&c.fixture.ns==ns&&c.fixture.name==name)return &c.fixture;
    return nullptr;
}
unsigned savedCount(Obj){return unsigned(saved.size());}
Class savedImageClass(Obj image,unsigned n){return saved[n].image==savedImageName(image)?&saved[n].fixture:nullptr;}
int savedOffset(Field f){return static_cast<FieldFixture *>(f)->offset;}
int savedSize(Class c){for(auto &s:saved)if(&s.fixture==c)return s.size;assert(false);return 0;}
void loadMetadata(const std::filesystem::path &p) {
    Reader r{readFile(p)};assert(r.b.size()>8&&std::memcmp(r.b.data(),"GF2META1",8)==0);r.cursor=8;
    saved.resize(r.word());
    for(auto &s:saved){
        s.image=r.text();auto full=r.text();auto dot=full.rfind('.');
        s.fixture.ns=dot==std::string::npos?"":full.substr(0,dot);s.fixture.name=dot==std::string::npos?full:full.substr(dot+1);
        s.parent=r.text();s.size=int(r.word());auto nf=r.word(),nm=r.word();
        for(uint32_t i{};i<nf;++i){FieldFixture f;f.name=r.text();f.type=r.text();f.flags=int(r.word());f.offset=int(r.word());s.fixture.fields.push_back(f);}
        for(uint32_t i{};i<nm;++i){MethodFixture m;m.name=r.text();m.result=r.text();m.flags=r.word();auto np=r.word();for(uint32_t j{};j<np;++j)m.parameters.push_back(r.text());s.fixture.methods.push_back(m);}
    }
    assert(r.cursor==r.b.size());classes.clear();
    for(auto &s:saved){for(auto &parent:saved)if((parent.fixture.ns.empty()?parent.fixture.name:parent.fixture.ns+"."+parent.fixture.name)==s.parent)s.fixture.parent=&parent.fixture;
        std::reverse(s.fixture.fields.begin(),s.fixture.fields.end());std::reverse(s.fixture.methods.begin(),s.fixture.methods.end());classes.push_back(&s.fixture);}
}
void setupSaved(Api &a, const Bytes &b) {
    configure(a);a.assemblies=savedAssemblies;a.assemblyImage=savedImage;a.imageName=savedImageName;
    a.classFromName=savedClassFromName;a.imageClassCount=savedCount;a.imageClass=savedImageClass;a.fieldOffset=savedOffset;a.instanceSize=savedSize;
    a.externalProfile=BindingProfile::parse(b,77,555);
    a.typeMigrations=a.externalProfile->types.data();a.typeMigrationCount=a.externalProfile->types.size();
    a.fieldMigrations=a.externalProfile->fields.data();a.fieldMigrationCount=a.externalProfile->fields.size();
    a.methodMigrations=a.externalProfile->methods.data();a.methodMigrationCount=a.externalProfile->methods.size();
}
Class owner(Api &a,const char *name){auto t=a.migrationType(name);assert(t);std::string s=name;auto dot=s.rfind('.');return a.find(t->image,dot==std::string::npos?"":s.substr(0,dot).c_str(),dot==std::string::npos?name:s.substr(dot+1).c_str());}
void replay(const Bytes &b,const std::filesystem::path &metadata) {
    loadMetadata(metadata);Api a;setupSaved(a,b);a.validateProfile();
    for(const auto &f:a.externalProfile->fields){auto result=a.field(owner(a,f.owner),f.name);assert(result&&std::string(a.fieldName(result))==f.target);}
    for(const auto &m:a.externalProfile->methods){auto result=a.method(owner(a,m.owner),m.name,int(bindingParameters(m.params).size()));assert(result&&std::string(a.methodName(result))==m.target);}
    auto f=a.externalProfile->fields.front();auto current=static_cast<FieldFixture *>(a.field(owner(a,f.owner),f.name));
    auto offset=current->offset;current->offset+=4;Api shifted;setupSaved(shifted,b);assert(rejected([&]{shifted.validateProfile();}));current->offset=offset;
    auto type=current->type;current->type="System.Invalid";Api changed;setupSaved(changed,b);assert(rejected([&]{changed.validateProfile();}));current->type=type;
    auto m=a.externalProfile->methods.back();auto target=static_cast<MethodFixture *>(const_cast<void *>(a.method(owner(a,m.owner),m.name,int(bindingParameters(m.params).size()))));
    auto name=target->name;target->name="ZZZZZZZZZZZ";Api stale;setupSaved(stale,b);assert(rejected([&]{stale.validateProfile();}));target->name=name;
    auto c=static_cast<ClassFixture *>(owner(a,m.owner));c->methods.push_back(*target);Api duplicate;setupSaved(duplicate,b);assert(rejected([&]{duplicate.validateProfile();}));
    std::printf("Saved metadata replay: %zu types, %zu fields, %zu methods; reversed declaration order, changed layouts and stale/duplicate methods rejected.\n",a.typeMigrationCount,a.fieldMigrationCount,a.methodMigrationCount);
}
}
int main(int argc,char **argv) {
    if(argc==3){replay(readFile(argv[1]),argv[2]);return 0;}
    auto bytes=compiledProfile();auto p=BindingProfile::parse(bytes,77,555);assert(p->types.size()==51&&p->fields.size()==79&&p->methods.size()==10);
    assert(rejected([&]{BindingProfile::parse(bytes,78,555);}));assert(rejected([&]{BindingProfile::parse(bytes,77,556);}));
    auto altered=bytes;altered[0]='X';assert(rejected([&]{BindingProfile::parse(altered,77,555);}));
    altered=bytes;altered[28]='0';assert(rejected([&]{BindingProfile::parse(altered,77,555);}));
    altered=bytes;altered[160]++;assert(rejected([&]{BindingProfile::parse(altered,77,555);}));
    assert(rejected([&]{BindingProfile::parse(compiledProfile(true),77,555);}));
    assert(rejected([&]{BindingProfile::parse(compiledProfile(false,true),77,555);}));
    assert(rejected([&]{BindingProfile::parse(compiledProfile(false,false,true),77,555);}));
    altered.resize(BindingProfile::maxBytes+1);assert(rejected([&]{BindingProfile::parse(altered,77,555);}));
    altered=bytes;altered[96]=255;assert(rejected([&]{BindingProfile::parse(altered,77,555);}));
    altered=bytes;altered[92]=0;assert(rejected([&]{BindingProfile::parse(altered,77,555);}));
    altered=bytes;altered.push_back(0);assert(rejected([&]{BindingProfile::parse(altered,77,555);}));
    for(size_t n{};n<bytes.size();n+=199){Bytes cut(bytes.begin(),bytes.begin()+n);assert(rejected([&]{BindingProfile::parse(cut,77,555);}));}
    altered=bytes;altered.pop_back();assert(rejected([&]{BindingProfile::parse(altered,77,555);}));
    auto pointer=p->types.front().target;for(unsigned i{};i<1000;++i)p->strings.push_back("owned text");assert(std::string(pointer)==migrationTypes[0].target);
    puts("External binding parser: full scope, process reuse/restart, malformed UTF-8, size/truncation/trailing data and owned string lifetime passed.");
}
