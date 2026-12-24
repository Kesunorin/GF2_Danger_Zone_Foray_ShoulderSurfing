#define main originalMetadataFixtures
#include "DynamicBindings.cpp"
#undef main
namespace {
int fieldOffset(Field f) {return static_cast<FieldFixture *>(f)->offset;}
int ownerSize(Class) {return 1024;}
Class declaredType(const void *type) {
    for(auto c:classes)if((c->ns.empty()?c->name:c->ns+"."+c->name)==typeName(type))return c;
    return nullptr;
}
std::string expand(std::string s) {
    for(size_t i{};(i=s.find('?',i))!=std::string::npos;i+=11)s.replace(i,1,"ZZZZZZZZZZZ");
    return s;
}
ClassFixture currentClass(Api &api,const char *logical,ClassFixture &parent) {
    auto spec=api.migrationType(logical);assert(spec);
    ClassFixture c;c.name=spec->target;
    std::string text=spec->shape;size_t begin{};
    while(begin<text.size()){
        auto end=text.find('\n',begin);auto row=text.substr(begin,end-begin);
        if(row.compare(0,2,"P:")==0){
            parent.name=expand(row.substr(2));if(!parent.name.empty())c.parent=&parent;
        }else if(row.compare(0,2,"F:")==0){
            auto last=row.rfind(':');auto prev=row.rfind(':',last-1);
            c.fields.push_back({row.substr(last+1).empty()?"ZZZZZZZZZZZ":row.substr(last+1),expand(row.substr(2,prev-2)),row.substr(prev+1,last-prev-1)=="true"?16:0});
        }else{
            auto last=row.rfind(':');auto open=row.find('(');auto close=row.rfind(')');
            c.methods.push_back({row.substr(last+1).empty()?"ZZZZZZZZZZZ":row.substr(last+1),expand(row.substr(2,open-2)),bindingParameters(expand(row.substr(open+1,close-open-1)).c_str())});
        }
        if(end==std::string::npos)break;begin=end+1;
    }
    return c;
}
void setup(Api &a){configure(a);a.fieldOffset=fieldOffset;a.instanceSize=ownerSize;a.classFromType=declaredType;}
}
int main(){
    Api base;setup(base);ClassFixture parent;
    auto actor=currentClass(base,"JDHIOAAODNO",parent);classes={&actor};
    assert(base.migrationValid(&actor));
    const MigrationField *record{};
    for(auto &f:migrationFields)if(std::string(f.owner)=="JDHIOAAODNO"&&std::string(f.name)=="ICHBHDHMBCJ"){record=&f;break;}
    assert(record);FieldFixture *f{};
    for(auto &item:actor.fields)if(coarseBinding(item.type)==coarseBinding(record->type)&&bool(item.flags&16)==bool(record->flags&16)){f=&item;break;}
    assert(f);f->name=record->target;f->type=record->type;f->flags=record->flags;f->offset=record->offset;
    Api good;setup(good);assert(good.field(&actor,record->name)==f);
    // FieldInfo supplies the current offset. A shift is valid; an offset into
    // the object header remains forbidden.
    f->offset=record->offset-8;Api shifted;setup(shifted);assert(shifted.field(&actor,record->name)==f);
    f->offset=8;Api headerOffset;setup(headerOffset);assert(rejected([&]{headerOffset.field(&actor,record->name);}));
    f->offset=1024;Api outsideOwner;setup(outsideOwner);assert(rejected([&]{outsideOwner.field(&actor,record->name);}));
    f->offset=record->offset;f->flags^=1;Api wrongFlags;setup(wrongFlags);assert(rejected([&]{wrongFlags.field(&actor,record->name);}));
    f->flags=record->flags;f->name="YYYYYYYYYYY";Api renamedField;setup(renamedField);
    assert(renamedField.field(&actor,record->name)==f);
    auto sameField=*f;actor.fields.push_back(sameField);Api ambiguousField;setup(ambiguousField);ambiguousField.migrationValidated[&actor]=true;
    assert(rejected([&]{ambiguousField.field(&actor,record->name);}));
    actor.fields.pop_back();f=nullptr;for(auto &item:actor.fields)if(item.name=="YYYYYYYYYYY"){f=&item;break;}
    assert(f);f->name=record->target;
    f->flags=record->flags;f->type="System.Int32";Api wrongShape;setup(wrongShape);assert(!wrongShape.migrationValid(&actor));
    ClassFixture aimParent;auto aim=currentClass(base,"MHCGGDLDEPF",aimParent);classes={&aim};
    const MigrationMethod *origin{};
    for(auto &m:migrationMethods)if(std::string(m.owner)=="MHCGGDLDEPF"&&std::string(m.name)=="CAFMBLFHEOK"){origin=&m;break;}
    assert(origin);MethodFixture *m{};
    for(auto &item:aim.methods)if(coarseBinding(item.result)==coarseBinding(origin->result)&&item.parameters==bindingParameters(origin->params)){m=&item;break;}
    assert(m);m->name=origin->target;m->result=origin->result;m->parameters=bindingParameters(origin->params);m->flags=origin->flags;
    auto argc=static_cast<int>(bindingParameters(origin->params).size());
    std::reverse(aim.methods.begin(),aim.methods.end());Api getter;setup(getter);auto found=getter.require(&aim,origin->name,argc);assert(std::string(methodName(found))==origin->target);
    // Duplicate same-signature target is rejected even when metadata shape is
    // cached. It must never fall back to the unrelated direction getter.
    auto clone=*static_cast<const MethodFixture *>(found);aim.methods.push_back(clone);Api duplicate;setup(duplicate);duplicate.migrationValidated[&aim]=true;
    assert(rejected([&]{duplicate.require(&aim,origin->name,static_cast<int>(clone.parameters.size()));}));
    // The migration catalog must continue to work when its target names
    // disappear in a subsequent update. Resolve the owner from its full shape
    // and retain the logical owner for member lookup.
    aim.methods.pop_back();
    auto beforeName=aim.name;aim.name="AAAAAAAAAAA";classes={&aim};Api renamed;setup(renamed);
    assert(renamed.find("Assembly-CSharp.dll","",origin->owner)==&aim);
    assert(renamed.require(&aim,origin->name,argc));
    assert(renamed.find("Assembly-CSharp.dll","",beforeName.c_str())==&aim);
    auto twin=aim;twin.name="BBBBBBBBBBB";classes={&aim,&twin};Api ambiguousOwner;setup(ambiguousOwner);
    assert(rejected([&]{ambiguousOwner.find("Assembly-CSharp.dll","",origin->owner);}));
    classes={&aim};aim.methods.push_back({"AddedFeature","System.Void",{},6});Api additiveOwner;setup(additiveOwner);
    assert(additiveOwner.find("Assembly-CSharp.dll","",origin->owner)==&aim);
    assert(additiveOwner.migrationValid(&aim));
    // A renamed getter with the same return type as another getter must stop,
    // even on a previously confirmed owner. Never infer semantics from order.
    auto getterName=std::string(methodName(additiveOwner.require(&aim,origin->name,argc)));
    for(auto &item:aim.methods){
        if(item.name==getterName)item.name="CCCCCCCCCCC";
        if(item.result==origin->result&&item.parameters==bindingParameters(origin->params))item.flags=origin->flags;
    }
    Api ambiguousGetter;setup(ambiguousGetter);ambiguousGetter.classMigrations[&aim]=base.migrationType(origin->owner);
    assert(rejected([&]{ambiguousGetter.require(&aim,origin->name,argc);}));
    // A reference type can itself be renamed. Match the complete declared
    // type through its migration, rather than comparing its old spelling or
    // accepting every obfuscated reference as equivalent.
    aim=currentClass(base,"MHCGGDLDEPF",aimParent);aim.name="DDDDDDDDDDD";
    actor=currentClass(base,"JDHIOAAODNO",parent);
    for(auto &item:actor.fields)if(coarseBinding(item.type)==coarseBinding(record->type)&&bool(item.flags&16)==bool(record->flags&16)){
        item.name=record->target;item.type=aim.name;item.flags=record->flags;item.offset=record->offset;break;
    }
    classes={&actor,&aim};Api linkedTypes;setup(linkedTypes);
    assert(linkedTypes.field(&actor,record->name));
    assert(linkedTypes.find("Assembly-CSharp.dll","",origin->owner)==&aim);
    assert(linkedTypes.namedClass(&aim,origin->owner));
    puts("Actor/aim migration: live offsets, header/type/flags guards, renamed/additive migration owners, logical/target aliases and ambiguous getter/type rejection passed.");
}
