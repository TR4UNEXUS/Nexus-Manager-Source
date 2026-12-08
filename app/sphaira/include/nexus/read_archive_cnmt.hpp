// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "nexus/usb_import_scan_core.hpp"
#include "nexus/nx_Client.hpp"
#include "yati/nx/nca.hpp"
#include "yati/nx/crypto.hpp"
#include "yati/nx/es.hpp"
namespace sphaira::nexusapp {
template<class Read>
Result ReadArchiveCnmt(const keys::Keys& keys,u64 logical_size,const nca::Header& header,
                       Read read_member,std::vector<u8>& raw,std::string& reason){
    namespace core=nexus::usb_import;
    reason="Metadata uses an unsupported or damaged filesystem layout."_nx;
    if(es::IsRightsIdValid(header.rights_id)){reason="The content metadata itself requires an unavailable title-key reader."_nx;return 0;}
    for(size_t index=0;index<NCA_SECTION_TOTAL;++index){
        const auto& fs=header.fs_header[index];const auto& section=header.fs_table[index];
        if(!section.IsValid())continue;
        if(!fs.IsValid()||fs.fs_type!=nca::FileSystemType_PFS0||fs.hash_type!=nca::HashType_HierarchicalSha256||
            section.GetOffset()<sizeof(header)||section.GetOffsetEnd()<=section.GetOffset()||section.GetOffsetEnd()>logical_size)continue;
        u8 fs_hash[32]{};sha256CalculateHash(fs_hash,&fs,sizeof(fs));
        if(std::memcmp(fs_hash,&header.fs_header_hash[index],sizeof(fs_hash)))continue;
        const auto& layer=fs.hash_data.hierarchical_sha256_data.pfs0_layer;
        if(fs.hash_data.hierarchical_sha256_data.layer_count!=2||layer.size<16||!core::Range(layer.offset,layer.size,section.GetSize()))continue;
        const bool encrypted=fs.encryption_type==nca::EncryptionType_AesCtr||fs.encryption_type==nca::EncryptionType_AesCtrSkipLayerHash;
        if(!encrypted&&fs.encryption_type!=nca::EncryptionType_None)continue;
        auto decrypted=header;
        if(encrypted){
            if(header.kaek_index>=3||header.GetKeyGeneration()>0x20)continue;
            const auto rc=nca::DecryptKeak(keys,decrypted);
            if(R_FAILED(rc)){reason="The system could not decrypt this metadata's content-key generation."_nx;continue;}
        }
        const auto read=[&](u64 offset,size_t size,std::vector<u8>& out)->Result{
            R_UNLESS(size<=core::MaxMetaBytes&&core::Range(offset,size,layer.size),nexus::Invalid);
            const u64 absolute=section.GetOffset()+layer.offset+offset,aligned=encrypted?absolute&~u64{15}:absolute,pad=absolute-aligned;
            R_UNLESS(core::Range(aligned,size+pad,logical_size),nexus::Invalid);out.resize(size+pad);
            R_TRY(read_member(aligned,out.data(),out.size()));
            if(encrypted){u8 ctr[16]{};crypto::SetCtr(ctr,fs.section_ctr,aligned);Aes128CtrContext ctx;aes128CtrContextCreate(&ctx,decrypted.key_area[2].area,ctr);aes128CtrCrypt(&ctx,out.data(),out.data(),out.size());}
            if(pad)out.erase(out.begin(),out.begin()+pad);
            return 0;
        };
        std::vector<u8> table;R_TRY(read(0,16,table));if(std::memcmp(table.data(),"PFS0",4))continue;
        const auto count=core::Read<u32>(table,4),strings=core::Read<u32>(table,8);
        const u64 table_size=16+u64(count)*24+strings;
        if(!count||count>1024||table_size>65536||table_size>layer.size)continue;
        R_TRY(read(0,table_size,table));u64 offset{},size{};
        if(!core::FindCnmt(table,layer.size,offset,size))continue;
        R_TRY(read(offset,size,raw));reason.clear();return 0;
    }
    return 0;
}

}
