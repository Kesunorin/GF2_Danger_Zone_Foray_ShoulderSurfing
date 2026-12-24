#include "../src/Runtime.h"
#include "../vendor/minhook/src/hde/hde64.c"
#include <cassert>
#include <cstdio>
#include <functional>
#include <fstream>
using namespace runtime;
namespace {
struct ImageFixture {
    unsigned char *memory = static_cast<unsigned char *>(VirtualAlloc(nullptr,0x20000,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE));
    IMAGE_NT_HEADERS64 *nt{};
    ImageFixture() {
        assert(memory); auto dos = reinterpret_cast<IMAGE_DOS_HEADER *>(memory);
        dos->e_magic = IMAGE_DOS_SIGNATURE; dos->e_lfanew = 128;
        nt = reinterpret_cast<IMAGE_NT_HEADERS64 *>(memory+128);
        nt->Signature = IMAGE_NT_SIGNATURE; nt->FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64;
        nt->FileHeader.NumberOfSections = 2; nt->FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER64);
        nt->OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC; nt->OptionalHeader.SizeOfImage = 0x20000;
        auto sections = IMAGE_FIRST_SECTION(nt);
        sections[0].VirtualAddress=0x1000; sections[0].Misc.VirtualSize=0x8000; sections[0].Characteristics=IMAGE_SCN_MEM_EXECUTE|IMAGE_SCN_MEM_READ;
        sections[1].VirtualAddress=0x9000; sections[1].Misc.VirtualSize=0x10000; sections[1].Characteristics=IMAGE_SCN_MEM_READ;
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION]={0xa000,3*sizeof(RUNTIME_FUNCTION)};
        auto functions = reinterpret_cast<RUNTIME_FUNCTION *>(memory+0xa000);
        functions[0]={0x1000,0x1100,0}; functions[1]={0x2000,0x2100,0}; functions[2]={0x3000,0x3200,0};
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT]={0x9000,0x1000};
        auto e = reinterpret_cast<IMAGE_EXPORT_DIRECTORY *>(memory+0x9000);
        e->NumberOfNames=e->NumberOfFunctions=1; e->AddressOfNames=0x9100; e->AddressOfNameOrdinals=0x9200; e->AddressOfFunctions=0x9300;
        *reinterpret_cast<DWORD *>(memory+0x9100)=0x9400;
        *reinterpret_cast<DWORD *>(memory+0x9300)=0x4000;
        strcpy_s(reinterpret_cast<char *>(memory+0x9400),64,"renamed_export");
        memcpy(memory+0x4000,"\x48\x8b\x41\x10\xc3",5);
    }
    ~ImageFixture(){VirtualFree(memory,0,MEM_RELEASE);}
    HMODULE module(){return reinterpret_cast<HMODULE>(memory);}
    void call(unsigned offset,unsigned target){memory[offset]=0xe8;auto relative=int32_t(target-offset-5);memcpy(memory+offset+1,&relative,4);memory[offset+5]=0xc3;}
    void entries() {
        const unsigned char invoker[]={0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x6c,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x81,0xec,0x20,0x08,0x00,0x00,0x48,0x8b,0x7a,0x50,0x4d,0x8b,0xe9,0x49,0x8b,0xf0,0x48,0x8b,0xda,0x4c,0x8b,0xf1};
        memcpy(memory+0x1000,invoker,sizeof(invoker)); call(0x1000+sizeof(invoker),0x2000); call(0x2000,0x3000);
        const unsigned char frame[]={0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x6c,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57,0x41,0x56,0x41,0x57,0x48,0x83,0xec,0x60,0x4c,0x8b,0x0d};
        memcpy(memory+0x3000,frame,sizeof(frame));
        memcpy(memory+0x301f,"\x49\x8b\xe8\x4c\x8b\x15",6);
        memcpy(memory+0x3029,"\x4c\x8b\xf2\x48\x8b\x3a\x4c\x8b\xf9",9);
        memcpy(memory+0x3078,"\x49\x8b\x1f\x8b\x73\x0c\x48\x85\xed",9);
        memcpy(memory+0x3087,"\x41\x8b\x7e\x24",4);
        for(unsigned off:{27u,37u}){int32_t displacement=0xb000-0x3000-off-4;memcpy(memory+0x3000+off,&displacement,4);}
    }
};
bool rejected(const std::function<void()> &action){try{action();return false;}catch(const std::exception&){return true;}}
void diskBaseline(const char *path) {
    std::ifstream stream(path,std::ios::binary);assert(stream);
    std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(stream)),{});
    auto dos=reinterpret_cast<IMAGE_DOS_HEADER *>(bytes.data());auto nt=reinterpret_cast<IMAGE_NT_HEADERS64 *>(bytes.data()+dos->e_lfanew);
    auto size=nt->OptionalHeader.SizeOfImage;
    auto memory=static_cast<unsigned char *>(VirtualAlloc(nullptr,size,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE));assert(memory);
    memcpy(memory,bytes.data(),nt->OptionalHeader.SizeOfHeaders);
    auto sections=IMAGE_FIRST_SECTION(nt);
    for(unsigned i=0;i<nt->FileHeader.NumberOfSections;++i)if(sections[i].SizeOfRawData)
        memcpy(memory+sections[i].VirtualAddress,bytes.data()+sections[i].PointerToRawData,sections[i].SizeOfRawData);
    RuntimeExports resolver(reinterpret_cast<HMODULE>(memory));
    for(const auto &spec:runtimeExportSpecs) {
        try { assert(resolver.resolve(spec.index)); }
        catch(const std::exception &error) { fprintf(stderr,"Baseline API %s: %s\n",spec.name,error.what()); throw; }
    }
    assert(resolver.fingerprintCount==43);
    RuntimeImage image(reinterpret_cast<HMODULE>(memory));
    // Recorded baseline addresses are reference assertions only, not production
    // inputs. Production starts from the current metadata Invoker pointer.
    assert(supportedInvoker(image,memory+0xb48840));
    assert(resolveFrameEntry(image,memory+0xb48840)==memory+0x775160);
    VirtualFree(memory,0,MEM_RELEASE);
    puts("Actual disk baseline: all 43 API fingerprints unique; metadata-anchored call graph reached the independently recorded frame entry. No game code executed.");
}
}
int main(int argc,char **argv) {
    ImageFixture fixture;
    RuntimeExports resolver(fixture.module());
    assert(resolver.resolve(0x23)==reinterpret_cast<FARPROC>(fixture.memory+0x4000));
    assert(resolver.fingerprintCount==1);
    strcpy_s(reinterpret_cast<char *>(fixture.memory+0x9400),64,"i21_changed_prefix");
    RuntimeExports shuffled(fixture.module());assert(shuffled.resolve(0x23)==reinterpret_cast<FARPROC>(fixture.memory+0x4000));
    auto e=reinterpret_cast<IMAGE_EXPORT_DIRECTORY *>(fixture.memory+0x9000);
    e->NumberOfNames=e->NumberOfFunctions=2;
    reinterpret_cast<DWORD *>(fixture.memory+0x9100)[1]=0x9480;reinterpret_cast<WORD *>(fixture.memory+0x9200)[1]=1;
    reinterpret_cast<DWORD *>(fixture.memory+0x9300)[1]=0x4100;strcpy_s(reinterpret_cast<char *>(fixture.memory+0x9480),64,"ambiguous_copy");
    memcpy(fixture.memory+0x4100,fixture.memory+0x4000,5);
    RuntimeExports ambiguous(fixture.module());assert(rejected([&]{ambiguous.resolve(0x23);}));
    e->NumberOfNames=e->NumberOfFunctions=1;
    fixture.memory[0x4003]=0x18;RuntimeExports changed(fixture.module());assert(rejected([&]{changed.resolve(0x23);}));
    fixture.memory[0x4003]=0x10;
    strcpy_s(reinterpret_cast<char *>(fixture.memory+0x9400),64,"il2cpp_class_get_name");
    RuntimeExports standard(fixture.module());assert(standard.resolve(0x23));assert(standard.standardCount==1);
    fixture.entries();RuntimeImage image(fixture.module());
    assert(resolveFrameEntry(image,fixture.memory+0x1000)==fixture.memory+0x3000);
    unsigned movedStack=0x840;memcpy(fixture.memory+0x101b,&movedStack,4);fixture.memory[0x3017]=0x70;
    assert(resolveFrameEntry(image,fixture.memory+0x1000)==fixture.memory+0x3000);
    fixture.memory[0x308a]=0x28;assert(rejected([&]{resolveFrameEntry(image,fixture.memory+0x1000);}));fixture.memory[0x308a]=0x24;
    fixture.call(0x2000,0x4000);assert(rejected([&]{resolveFrameEntry(image,fixture.memory+0x1000);}));fixture.call(0x2000,0x3000);
    fixture.memory[0x1022]=0x58;assert(rejected([&]{resolveFrameEntry(image,fixture.memory+0x1000);}));fixture.memory[0x1022]=0x50;
    fixture.nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION].Size=4*sizeof(RUNTIME_FUNCTION);
    reinterpret_cast<RUNTIME_FUNCTION *>(fixture.memory+0xa000)[3]={0x5000,0x5200,0};
    memcpy(fixture.memory+0x5000,fixture.memory+0x3000,0x100);
    for(unsigned off:{27u,37u}){int32_t displacement=0xb000-0x5000-off-4;memcpy(fixture.memory+0x5000+off,&displacement,4);}
    fixture.call(0x2005,0x5000);assert(rejected([&]{resolveFrameEntry(image,fixture.memory+0x1000);}));fixture.call(0x2000,0x3000);
    // Unrelated generic prologues, disconnected matching functions, data-page
    // frame references, and malformed tables must never produce a Hook target.
    int32_t textTarget=0x4000-0x3000-27-4;memcpy(fixture.memory+0x301b,&textTarget,4);
    assert(rejected([&]{resolveFrameEntry(image,fixture.memory+0x1000);}));
    e->AddressOfFunctions=0xffffffff;assert(rejected([&]{RuntimeExports bad(fixture.module());}));
    assert(coarseBinding("List<ABCDEFGHIJK[]>")=="List<?[]>");
    assert(coarseBinding("ABCDEFGHIJKx")!="?x");
    assert(stableBinding("PlayerCrosshair")=="PlayerCrosshair");
    puts("Dynamic runtime fixtures: exports renamed/shuffled, standard names, ambiguity, changed layout, relocated call graph, disconnected entry, ABI mismatch and malformed PE rejected/passed as expected.");
    if(argc==2) {
        try { diskBaseline(argv[1]); }
        catch(const std::exception &error) { fprintf(stderr,"Baseline verification failed: %s\n",error.what()); return 1; }
    }
}
