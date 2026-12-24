#include "../src/Runtime.h"
#include <cassert>
#include <cstdio>
#include <functional>
using namespace runtime;
namespace {
struct FieldFixture {std::string name,type;int flags{},offset{16};};
struct MethodFixture {std::string name,result;std::vector<std::string> parameters;unsigned flags{};};
struct ClassFixture {std::string name,ns;ClassFixture *parent{};std::vector<FieldFixture> fields;std::vector<MethodFixture> methods;};
std::vector<ClassFixture *> classes;
Obj imageToken=reinterpret_cast<Obj>(0x12345),assemblyToken=reinterpret_cast<Obj>(0x23456);
int enumerations{};
const char *className(Class c){return static_cast<ClassFixture *>(c)->name.c_str();}
const char *classNamespace(Class c){return static_cast<ClassFixture *>(c)->ns.c_str();}
Class classParent(Class c){return static_cast<ClassFixture *>(c)->parent;}
Class classFromName(Obj,const char *ns,const char *name){for(auto c:classes)if(c->name==name&&c->ns==ns)return c;return nullptr;}
Field field(Class c,const char *name){for(auto &f:static_cast<ClassFixture *>(c)->fields)if(f.name==name)return &f;return nullptr;}
Method method(Class c,const char *name,int argc){for(auto &m:static_cast<ClassFixture *>(c)->methods)if(m.name==name&&int(m.parameters.size())==argc)return &m;return nullptr;}
Field fields(Class c,void **iterator){auto n=reinterpret_cast<uintptr_t>(*iterator);auto &list=static_cast<ClassFixture *>(c)->fields;if(n>=list.size())return nullptr;*iterator=reinterpret_cast<void *>(n+1);return &list[n];}
Method methods(Class c,void **iterator){auto n=reinterpret_cast<uintptr_t>(*iterator);auto &list=static_cast<ClassFixture *>(c)->methods;if(n>=list.size())return nullptr;*iterator=reinterpret_cast<void *>(n+1);return &list[n];}
const char *fieldName(Field f){return static_cast<FieldFixture *>(f)->name.c_str();}
const void *fieldType(Field f){return &static_cast<FieldFixture *>(f)->type;}
int fieldFlags(Field f){return static_cast<FieldFixture *>(f)->flags;}
const char *methodName(Method m){return static_cast<const MethodFixture *>(m)->name.c_str();}
const void *methodResult(Method m){return &static_cast<const MethodFixture *>(m)->result;}
const void *methodParam(Method m,unsigned n){return &static_cast<const MethodFixture *>(m)->parameters.at(n);}
unsigned methodParamCount(Method m){return static_cast<unsigned>(static_cast<const MethodFixture *>(m)->parameters.size());}
unsigned methodFlags(Method m,unsigned *){return static_cast<const MethodFixture *>(m)->flags;}
const char *typeName(const void *t){return static_cast<const std::string *>(t)->c_str();}
unsigned imageClassCount(Obj){++enumerations;return static_cast<unsigned>(classes.size());}
Class imageClass(Obj,unsigned n){return classes.at(n);}
Obj domainGet(){return imageToken;}
Obj *assemblies(Obj,size_t *count){*count=1;return &assemblyToken;}
Obj assemblyImage(Obj){return imageToken;}
const char *imageName(Obj){return "Assembly-CSharp.dll";}
void configure(Api &api){api.bindingsEnabled=true;api.className=className;api.classNamespace=classNamespace;api.classParent=classParent;
 api.classFromName=classFromName;api.fieldRaw=field;api.methodRaw=method;api.fields=fields;api.methods=methods;api.fieldName=fieldName;
 api.fieldType=fieldType;api.fieldFlags=fieldFlags;api.methodName=methodName;api.methodResult=methodResult;api.methodParam=methodParam;
 api.methodParamCount=methodParamCount;api.methodFlags=methodFlags;api.typeName=typeName;api.imageClassCount=imageClassCount;api.imageClass=imageClass;
 api.domainGet=domainGet;api.assemblies=assemblies;api.assemblyImage=assemblyImage;api.imageName=imageName;}
bool rejected(const std::function<void()> &action){try{action();return false;}catch(const std::exception &){return true;}}
ClassFixture makeClass(const BindingClass &spec) {
 ClassFixture result;std::string name=spec.name;auto dot=name.rfind('.');result.ns=dot==std::string::npos?"":name.substr(0,dot);result.name=dot==std::string::npos?name:name.substr(dot+1);
 for(unsigned i=0;i<spec.fieldCount;++i){const auto &f=bindingFields[spec.fieldStart+i];result.fields.push_back({f.name,f.type,f.isStatic?16:0});}
 for(unsigned i=0;i<spec.methodCount;++i){const auto &m=bindingMethods[spec.methodStart+i];result.methods.push_back({m.name,m.result,bindingParameters(m.parameters)});}
 return result;
}
}
int main(){
 Api lookup;configure(lookup);auto spec=lookup.descriptor(std::string("MHCGGDLDEPF"),"Assembly-CSharp.dll");assert(spec);
 auto actor=makeClass(*spec);ClassFixture parent;
 std::string shape=spec->shape;auto p=shape.find("P:");assert(p!=std::string::npos);auto parentName=shape.substr(p+2,shape.find('\n',p)-p-2);
 auto q=parentName.find('?');if(q!=std::string::npos)parentName.replace(q,1,"ZZZZZZZZZZZ");auto dot=parentName.rfind('.');
 parent.ns=dot==std::string::npos?"":parentName.substr(0,dot);parent.name=dot==std::string::npos?parentName:parentName.substr(dot+1);if(!parentName.empty())actor.parent=&parent;
 actor.name="AAAAAAAAAAA";classes={&actor};
 Api api;configure(api);auto resolved=api.find("Assembly-CSharp.dll","",spec->name);assert(resolved==&actor&&api.resolvedClasses==1);
 auto count=enumerations;assert(api.find("Assembly-CSharp.dll","",spec->name)==&actor&&enumerations==count);
 // A renamed member with a unique declared type/staticness is resolvable.
 size_t uniqueField=actor.fields.size();
 for(size_t i=0;i<actor.fields.size();++i){unsigned n{};for(auto &f:actor.fields)if(f.type==actor.fields[i].type&&f.flags==actor.fields[i].flags)++n;if(n==1&&obfuscatedBinding(actor.fields[i].name)){uniqueField=i;break;}}
 assert(uniqueField<actor.fields.size());auto fieldAlias=actor.fields[uniqueField].name;actor.fields[uniqueField].name="BBBBBBBBBBB";
 assert(api.field(&actor,fieldAlias.c_str())==&actor.fields[uniqueField]&&api.resolvedFields==1);
 size_t uniqueMethod=actor.methods.size();
 for(size_t i=0;i<actor.methods.size();++i){unsigned n{};for(auto &m:actor.methods)if(m.parameters==actor.methods[i].parameters&&m.result==actor.methods[i].result)++n;if(n==1&&obfuscatedBinding(actor.methods[i].name)){uniqueMethod=i;break;}}
 assert(uniqueMethod<actor.methods.size());auto methodAlias=actor.methods[uniqueMethod].name;auto argc=static_cast<int>(actor.methods[uniqueMethod].parameters.size());actor.methods[uniqueMethod].name="CCCCCCCCCCC";
 assert(api.require(&actor,methodAlias.c_str(),argc)==&actor.methods[uniqueMethod]&&api.resolvedMethods==1);
 // Restoring a name while changing its type must fail, never fall through to
 // another same-shaped member. Existing names still require signature checks.
 actor.fields[uniqueField].name=fieldAlias;actor.fields[uniqueField].type="System.Int32";
 Api changed;configure(changed);changed.classSpecs[&actor]=spec;assert(rejected([&]{changed.field(&actor,fieldAlias.c_str());}));
 actor.fields[uniqueField].type=bindingFields[spec->fieldStart+uniqueField].type;
 // Same-signature getters represent different semantics. Remove both names:
 // structural resolution must reject the pair instead of selecting the first.
 bool getterCase{};
 for(size_t i=0;i<actor.methods.size()&&!getterCase;++i)for(size_t j=i+1;j<actor.methods.size();++j){
  auto &a=actor.methods[i];auto &b=actor.methods[j];if(a.parameters!=b.parameters||a.result!=b.result||!obfuscatedBinding(a.name)||!obfuscatedBinding(b.name))continue;
  auto alias=a.name;a.name="DDDDDDDDDDD";b.name="EEEEEEEEEEE";Api duplicate;configure(duplicate);duplicate.classSpecs[&actor]=spec;
  assert(rejected([&]{duplicate.method(&actor,alias.c_str(),static_cast<int>(a.parameters.size()));}));getterCase=true;break;
 }
 assert(getterCase);
 // A new type with the same full structure makes class matching ambiguous.
 actor=makeClass(*spec);actor.name="AAAAAAAAAAA";actor.parent=parentName.empty()?nullptr:&parent;
 auto twin=actor;twin.name="FFFFFFFFFFF";classes={&actor,&twin};Api duplicateClass;configure(duplicateClass);
 assert(rejected([&]{duplicateClass.find("Assembly-CSharp.dll","",spec->name);}));
 // Named classes may gain unrelated fields without invalidating their existing
 // members. Rename recovery, however, requires a confirmed complete shape.
 actor.name=spec->name;actor.fields.push_back({"NewFeature","System.Boolean",0});classes={&actor};Api additive;configure(additive);
 assert(additive.find("Assembly-CSharp.dll","",spec->name)==&actor);
 assert(additive.field(&actor,bindingFields[spec->fieldStart].name));
 actor.methods.push_back({"GetComponent","UnityEngine.Component",{"System.String"}});
 actor.methods.push_back({"GetComponent","UnityEngine.Component",{"System.Type"}});
 assert(additive.requireTyped(&actor,"GetComponent",{"System.Type"},"UnityEngine.Component")==&actor.methods.back());
 actor.methods.push_back(actor.methods.back());
 assert(rejected([&]{additive.requireTyped(&actor,"GetComponent",{"System.Type"},"UnityEngine.Component");}));
 puts("Metadata compatibility fixtures: class/member renaming, unique graph relationships, caching, changed named signatures, ambiguous same-signature getters/types and additive updates passed.");
 return 0;
}
