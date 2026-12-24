"""Read bounded CLI metadata/code from disk; no loading or execution of assemblies."""
import struct
from pathlib import Path


class ManagedCode:
    def __init__(self, path):
        self.data = Path(path).read_bytes()
        pe = self.u32(0x3c)
        if self.data[:2] != b'MZ' or self.data[pe:pe+4] != b'PE\0\0':
            raise ValueError('Not a PE image')
        sections = self.u16(pe+6)
        opt = pe+24
        directory = opt+(112 if self.u16(opt) == 0x20b else 96)
        self.sections = [struct.unpack_from('<8sIIII', self.data, opt+self.u16(pe+20)+40*i)
                         for i in range(sections)]
        cli = self.offset(self.u32(directory+14*8))
        md = self.offset(self.u32(cli+8))
        if self.data[md:md+4] != b'BSJB':
            raise ValueError('Not managed metadata')
        pos = md+16+self.u32(md+12)
        pos = (pos+3)&~3
        streams = self.u16(pos+2)
        pos += 4
        self.streams = {}
        for _ in range(streams):
            offset, length = struct.unpack_from('<II', self.data, pos)
            end = self.data.index(0, pos+8, pos+40)
            name = self.data[pos+8:end].decode('ascii')
            self.streams[name] = (md+offset, length)
            pos = (end+4)&~3
        table = self.streams.get('#~', self.streams.get('#-'))[0]
        heaps = self.data[table+6]
        self.string_size = 4 if heaps&1 else 2
        self.blob_size = 4 if heaps&4 else 2
        guid = 4 if heaps&2 else 2
        valid = struct.unpack_from('<Q', self.data, table+8)[0]
        pos = table+24
        self.counts = {}
        for t in range(64):
            if valid & (1<<t):
                self.counts[t] = self.u32(pos)
                pos += 4
        idx = lambda t: 4 if self.counts.get(t, 0) >= 65536 else 2
        coded = lambda bits, ts: 4 if max(self.counts.get(t, 0) for t in ts) >= (1<<(16-bits)) else 2
        s, b = self.string_size, self.blob_size
        # Standard CLI table widths, including the local-signature table.
        schemas = [([2,s,guid,guid,guid]),
                   ([coded(2,[0,26,35,1]),s,s]),
                   ([4,s,s,coded(2,[2,1,27]),idx(4),idx(6)]),
                   ([idx(4)]),([2,s,b]),([idx(6)]),
                   ([4,2,2,s,b,idx(8)]),([idx(8)]),([2,2,s]),
                   ([idx(2),coded(2,[2,1,27])]),
                   ([coded(3,[2,1,26,6,27]),s,b]),
                   ([2,coded(2,[4,8,23]),b]),
                   ([coded(5,[6,4,1,2,8,9,10,0,14,23,20,17,26,27,32,35,38,39,40,42,44,43]),coded(3,[6,10]),b]),
                   ([coded(1,[4,8]),b]),([2,coded(2,[2,6,32]),b]),
                   ([2,4,idx(2)]),([4,idx(4)]),([b]),
                   ([idx(2),idx(20)]),([idx(20)]),([2,s,coded(2,[2,1,27])]),
                   ([idx(2),idx(23)]),([idx(23)]),([2,s,b]),
                   ([2,idx(6),coded(1,[20,23])]),
                   ([idx(2),coded(1,[6,10]),coded(1,[6,10])]),([s]),([b]),
                   ([2,coded(1,[4,6]),s,idx(26)]),([4,idx(4)]),([4,4]),([4]),
                   ([4,2,2,2,2,4,b,s,s]),([4]),([4,4,4]),
                   ([2,2,2,2,4,b,s,s,b]),([4,idx(35)]),([4,4,4,idx(35)]),
                   ([4,s,b]),([4,4,s,s,coded(2,[38,35,39])]),
                   ([4,4,s,coded(2,[38,35,39])]),([idx(2),idx(2)]),
                   ([2,2,coded(1,[2,6]),s]),([coded(1,[6,10]),b]),
                   ([idx(42),coded(2,[2,1,27])])]
        self.tables = {}
        for t, widths in enumerate(schemas):
            size = sum(widths)
            self.tables[t] = [self.row(pos+i*size, widths) for i in range(self.counts.get(t,0))]
            pos += size*self.counts.get(t,0)
        self.type_names = {}
        for t in [1,2]:
            for i, row in enumerate(self.tables[t],1):
                name, ns = self.string(row[1]), self.string(row[2])
                self.type_names[t,i] = ns+'.'+name if ns else name
        for child,parent in self.tables[41]:
            self.type_names[2,child]=self.type_names[2,parent]+'.'+self.type_names[2,child].rsplit('.',1)[-1]
        self.owners = {}
        self.methods_by_type = {}
        for i,row in enumerate(self.tables[2]):
            name = self.type_names[2,i+1]
            next_row = self.tables[2][i+1] if i+1<len(self.tables[2]) else None
            for table, column in [(4,4),(6,5)]:
                end = next_row[column] if next_row else len(self.tables[table])+1
                for rid in range(row[column],end): self.owners[table,rid] = name
                if table == 6: self.methods_by_type[name] = list(range(row[column],end))

    def u16(self, offset): return struct.unpack_from('<H',self.data,offset)[0]
    def u32(self, offset): return struct.unpack_from('<I',self.data,offset)[0]
    def row(self,pos,widths):
        result=[]
        for width in widths:
            result.append(int.from_bytes(self.data[pos:pos+width],'little'));pos+=width
        return result
    def offset(self,rva):
        for _,vs,va,size,start in self.sections:
            if va<=rva<va+max(vs,size):
                if rva-va>=size: raise ValueError('RVA outside file-backed section')
                return start+rva-va
        raise ValueError('Unmapped RVA')
    def string(self,index):
        start,length=self.streams['#Strings'];pos=start+index
        return self.data[pos:self.data.index(0,pos,start+length)].decode('utf-8')
    def resolve(self,token):
        table,rid=token>>24,token&0xffffff
        if (table,rid) in self.type_names:return self.type_names[table,rid]
        if table in (4,6) and (table,rid) in self.owners:
            row=self.tables[table][rid-1]
            return self.owners[table,rid]+'.'+self.string(row[1 if table==4 else 3])
        if table==10 and 1<=rid<=len(self.tables[10]):
            parent,name,_=self.tables[10][rid-1]
            pt=[2,1,26,6,27][parent&7] if (parent&7)<5 else -1
            return self.resolve((pt<<24)|(parent>>3))+'.'+self.string(name)
        return 'token:'+hex(token)
    def type_signature(self,data,pos=0):
        primitive={1:'System.Void',2:'System.Boolean',3:'System.Char',4:'System.SByte',5:'System.Byte',
                   6:'System.Int16',7:'System.UInt16',8:'System.Int32',9:'System.UInt32',10:'System.Int64',
                   11:'System.UInt64',12:'System.Single',13:'System.Double',14:'System.String',
                   24:'System.IntPtr',25:'System.UIntPtr',28:'System.Object',22:'System.TypedReference'}
        kind=data[pos];pos+=1
        if kind in primitive:return primitive[kind],pos
        if kind in (15,16,29):
            t,pos=self.type_signature(data,pos)
            return t+{15:'*',16:'&',29:'[]'}[kind],pos
        if kind in (17,18):
            token,pos=self.compressed(data,pos)
            table=[2,1,27][token&3] if token&3<3 else -1
            return self.type_token((table<<24)|(token>>2)),pos
        if kind in (19,30):
            index,pos=self.compressed(data,pos)
            return ('!' if kind==19 else '!!')+str(index),pos
        if kind==21:
            owner,pos=self.type_signature(data,pos);count,pos=self.compressed(data,pos);args=[]
            for _ in range(count):
                t,pos=self.type_signature(data,pos);args.append(t)
            return owner.split('`')[0]+'<'+','.join(args)+'>',pos
        if kind==20:
            owner,pos=self.type_signature(data,pos);rank,pos=self.compressed(data,pos)
            count,pos=self.compressed(data,pos)
            for _ in range(count):_,pos=self.compressed(data,pos)
            count,pos=self.compressed(data,pos)
            for _ in range(count):_,pos=self.compressed(data,pos)
            return owner+'['+','*(rank-1)+']',pos
        if kind in (31,32):
            _,pos=self.compressed(data,pos)
            return self.type_signature(data,pos)
        if kind==69:return self.type_signature(data,pos)
        raise ValueError('Unsupported CLI signature element '+hex(kind))
    def type_token(self,token):
        table,rid=token>>24,token&0xffffff
        if table in (1,2):return self.type_names[table,rid]
        if table==27:return self.type_signature(self.blob(self.tables[27][rid-1][0]))[0]
        raise ValueError('Unsupported type token '+hex(token))
    def method_signature(self,data):
        flags=data[0];pos=1
        if flags&16:_,pos=self.compressed(data,pos)
        count,pos=self.compressed(data,pos);result,pos=self.type_signature(data,pos);params=[]
        for _ in range(count):
            if data[pos]==65:pos+=1
            t,pos=self.type_signature(data,pos);params.append(t)
        return result,params,bool(flags&32)
    def token_detail(self,token):
        table,rid=token>>24,token&0xffffff
        if table in (1,2,27):return dict(kind='type',type=self.type_token(token))
        if table==4:
            row=self.tables[4][rid-1];sig=self.blob(row[2])
            if sig[0]!=6:raise ValueError('Invalid field signature')
            t,_=self.type_signature(sig,1)
            return dict(kind='field',owner=self.owners[4,rid],name=self.string(row[1]),type=t,static=bool(row[0]&16))
        if table==6:
            row=self.tables[6][rid-1];result,params,instance=self.method_signature(self.blob(row[4]))
            return dict(kind='method',owner=self.owners[6,rid],name=self.string(row[3]),result=result,params=params,static=not instance)
        if table==10:
            parent,name,sig=self.tables[10][rid-1];pt=[2,1,26,6,27][parent&7];pr=parent>>3
            owner=self.type_token((pt<<24)|pr) if pt in (2,1,27) else self.resolve((pt<<24)|pr)
            blob=self.blob(sig)
            if blob[0]==6:
                t,_=self.type_signature(blob,1)
                return dict(kind='field',owner=owner,name=self.string(name),type=t,static=None)
            result,params,instance=self.method_signature(blob)
            return dict(kind='method',owner=owner,name=self.string(name),result=result,params=params,static=not instance)
        if table==43:
            method,blob=self.tables[43][rid-1];base=self.token_detail(((10 if method&1 else 6)<<24)|(method>>1))
            signature=self.blob(blob)
            if signature[0]!=10:raise ValueError('Invalid generic method instance')
            count,pos=self.compressed(signature,1);args=[]
            for _ in range(count):
                t,pos=self.type_signature(signature,pos);args.append(t)
            return {**base,'genericArgs':args}
        if table==0x70:
            start,length=self.streams['#US'];size,pos=self.compressed(self.data,start+rid)
            if pos+size>start+length:raise ValueError('User string bound')
            return dict(kind='string',value=self.data[pos:pos+max(0,size-1)].decode('utf-16le'))
        raise ValueError('Unsupported code token '+hex(token))
    @staticmethod
    def compressed(data,pos):
        first=data[pos]
        if first<128:return first,pos+1
        if first<192:return ((first&63)<<8)|data[pos+1],pos+2
        if first<224:return ((first&31)<<24)|int.from_bytes(data[pos+1:pos+4],'big'),pos+4
        raise ValueError('Invalid CLI compressed integer')
    def blob(self,index):
        start,length=self.streams['#Blob'];pos=start+index
        size,pos=self.compressed(self.data,pos)
        if pos+size>start+length:raise ValueError('Blob bound')
        return self.data[pos:pos+size]
    def body_info(self,rid):
        row=self.tables[6][rid-1];rva=row[0]
        if not rva:return None
        pos=self.offset(rva);kind=self.data[pos]&3
        if kind==2:header=1;size=self.data[pos]>>2
        elif kind==3:header=(self.u16(pos)>>12)*4;size=self.u32(pos+4)
        else:raise ValueError('Unsupported method header')
        if header not in (1,12) or size>1000000:raise ValueError('Method body bound')
        locals_count=0
        if header==12 and self.u32(pos+8):
            token=self.u32(pos+8)
            if token>>24!=17:raise ValueError('Unexpected local signature token')
            signature=self.blob(self.tables[17][(token&0xffffff)-1][0])
            if signature[0]!=7:raise ValueError('Unexpected local signature')
            locals_count,_=self.compressed(signature,1)
        end=pos+header+size;exceptions=0
        if header==12 and self.u16(pos)&8:
            section=(end+3)&~3
            while True:
                kind=self.data[section]
                if kind&0x3f!=1:raise ValueError('Unexpected method section')
                fat=bool(kind&0x40)
                length=int.from_bytes(self.data[section+1:section+4],'little') if fat else self.data[section+1]
                stride=24 if fat else 12
                if length<4 or (length-4)%stride:raise ValueError('Exception section bound')
                exceptions+=(length-4)//stride;end=section+length
                if not kind&0x80:break
                section=(end+3)&~3
        return dict(raw=self.data[pos:end],header=header,size=size,locals=locals_count,exceptions=exceptions)
    def body(self,rid,key=0):
        info=self.body_info(rid)
        if info is None:return None
        raw,h,size=info['raw'],info['header'],info['size']
        return raw[:h]+bytes(x^key for x in raw[h:h+size])+raw[h+size:]
    def decrypted_body(self,rid):
        info=self.body_info(rid)
        if info is None:return None
        raw,h,size=info['raw'],info['header'],info['size']
        # Audited current client Transformer: decimal uint64 key made from
        # codeSize * max(localCount,2 when zero) * max(EHCount,2 when zero).
        seed=(size*(info['locals'] or 2)*(info['exceptions'] or 2))&0xffffffff
        key=str((seed<<32)|seed).encode('ascii')
        return raw[:h]+bytes(x^key[i%len(key)] for i,x in enumerate(raw[h:h+size]))+raw[h+size:]
