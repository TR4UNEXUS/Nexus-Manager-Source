#include "nexus/localize.hpp"
#include "ui/error_box.hpp"
#include "ui/nvg_util.hpp"
#include "ui/nexus_dialog.hpp"
#include "nexus/error_presentation.hpp"
#include "app.hpp"
#include "i18n.hpp"

namespace sphaira::ui {
namespace {

auto GetModule(Result rc) -> const char* {
    switch (R_MODULE(rc)) {
        case Module_Svc: return "Svc";
        case Module_Fs: return "Fs";
        case Module_Os: return "Os";
        case Module_Ncm: return "Ncm";
        case Module_Ns: return "Ns";
        case Module_Spl: return "Spl";
        case Module_Applet: return "Applet";
        case Module_Usb: return "Usb";
        case Module_Irsensor: return "Irsensor";
        case Module_Libnx: return "Libnx";
        case Module_Sphaira: return "Nexus Manager";
    }

    return nullptr;
}
auto GetCodeMessage(Result rc) -> const char* {
    switch (rc) {
        case Result_XciInvalidHeader: return "Invalid or truncated XCI/XCZ container"_nx;
        case Result_NspInvalidHeader: return "Invalid or truncated NSP/NSZ container"_nx;
        case SvcError_TimedOut: return "SvcError_TimedOut";
        case SvcError_Cancelled: return "SvcError_Cancelled";

        case FsError_PathNotFound: return "FsError_PathNotFound";
        case FsError_PathAlreadyExists: return "FsError_PathAlreadyExists";
        case FsError_TargetLocked: return "FsError_TargetLocked";
        case FsError_TooLongPath: return "FsError_TooLongPath";
        case FsError_InvalidCharacter: return "FsError_InvalidCharacter";
        case FsError_InvalidOffset: return "FsError_InvalidOffset";
        case FsError_InvalidSize: return "FsError_InvalidSize";

        case Result_TransferCancelled: return "SphairaError_TransferCancelled";
        case Result_StreamBadSeek: return "SphairaError_StreamBadSeek";
        case Result_FsTooManyEntries: return "SphairaError_FsTooManyEntries";
        case Result_FsNewPathTooLarge: return "SphairaError_FsNewPathTooLarge";
        case Result_FsInvalidType: return "SphairaError_FsInvalidType";
        case Result_FsEmpty: return "SphairaError_FsEmpty";
        case Result_FsAlreadyRoot: return "SphairaError_FsAlreadyRoot";
        case Result_FsNoCurrentPath: return "SphairaError_FsNoCurrentPath";
        case Result_FsBrokenCurrentPath: return "SphairaError_FsBrokenCurrentPath";
        case Result_FsIndexOutOfBounds: return "SphairaError_FsIndexOutOfBounds";
        case Result_FsFsNotActive: return "SphairaError_FsFsNotActive";
        case Result_FsNewPathEmpty: return "SphairaError_FsNewPathEmpty";
        case Result_FsLoadingCancelled: return "SphairaError_FsLoadingCancelled";
        case Result_FsBrokenRoot: return "SphairaError_FsBrokenRoot";
        case Result_FsUnknownStdioError: return "SphairaError_FsUnknownStdioError";
        case Result_FsStdioFailedToSeek: return "SphairaError_FsStdioFailedToSeek";
        case Result_FsStdioFailedToRead: return "SphairaError_FsStdioFailedToRead";
        case Result_FsStdioFailedToWrite: return "SphairaError_FsStdioFailedToWrite";
        case Result_FsStdioFailedToOpenFile: return "SphairaError_FsStdioFailedToOpenFile";
        case Result_FsStdioFailedToCreate: return "SphairaError_FsStdioFailedToCreate";
        case Result_FsStdioFailedToTruncate: return "SphairaError_FsStdioFailedToTruncate";
        case Result_FsStdioFailedToFlush: return "SphairaError_FsStdioFailedToFlush";
        case Result_FsStdioFailedToCreateDirectory: return "SphairaError_FsStdioFailedToCreateDirectory";
        case Result_FsStdioFailedToDeleteFile: return "SphairaError_FsStdioFailedToDeleteFile";
        case Result_FsStdioFailedToDeleteDirectory: return "SphairaError_FsStdioFailedToDeleteDirectory";
        case Result_FsStdioFailedToOpenDirectory: return "SphairaError_FsStdioFailedToOpenDirectory";
        case Result_FsStdioFailedToRename: return "SphairaError_FsStdioFailedToRename";
        case Result_FsStdioFailedToStat: return "SphairaError_FsStdioFailedToStat";
        case Result_FsReadOnly: return "SphairaError_FsReadOnly";
        case Result_FsNotActive: return "SphairaError_FsNotActive";
        case Result_FsFailedStdioStat: return "SphairaError_FsFailedStdioStat";
        case Result_FsFailedStdioOpendir: return "SphairaError_FsFailedStdioOpendir";
        case Result_NroBadMagic: return "SphairaError_NroBadMagic";
        case Result_NroBadSize: return "SphairaError_NroBadSize";
        case Result_AppFailedMusicDownload: return "SphairaError_AppFailedMusicDownload";
        case Result_CurlFailedEasyInit: return "SphairaError_CurlFailedEasyInit";
        case Result_DumpFailedNetworkUpload: return "SphairaError_DumpFailedNetworkUpload";
        case Result_UnzOpen2_64: return "SphairaError_UnzOpen2_64";
        case Result_UnzGetGlobalInfo64: return "SphairaError_UnzGetGlobalInfo64";
        case Result_UnzLocateFile: return "SphairaError_UnzLocateFile";
        case Result_UnzGoToFirstFile: return "SphairaError_UnzGoToFirstFile";
        case Result_UnzGoToNextFile: return "SphairaError_UnzGoToNextFile";
        case Result_UnzOpenCurrentFile: return "SphairaError_UnzOpenCurrentFile";
        case Result_UnzGetCurrentFileInfo64: return "SphairaError_UnzGetCurrentFileInfo64";
        case Result_UnzReadCurrentFile: return "SphairaError_UnzReadCurrentFile";
        case Result_ZipOpen2_64: return "SphairaError_ZipOpen2_64";
        case Result_ZipOpenNewFileInZip: return "SphairaError_ZipOpenNewFileInZip";
        case Result_ZipWriteInFileInZip: return "SphairaError_ZipWriteInFileInZip";
        case Result_MmzBadLocalHeaderSig: return "SphairaError_MmzBadLocalHeaderSig";
        case Result_MmzBadLocalHeaderRead: return "SphairaError_MmzBadLocalHeaderRead";
        case Result_FileBrowserFailedUpload: return "SphairaError_FileBrowserFailedUpload";
        case Result_FileBrowserDirNotDaybreak: return "SphairaError_FileBrowserDirNotDaybreak";
        case Result_AppstoreFailedZipDownload: return "SphairaError_AppstoreFailedZipDownload";
        case Result_AppstoreFailedMd5: return "SphairaError_AppstoreFailedMd5";
        case Result_AppstoreFailedParseManifest: return "SphairaError_AppstoreFailedParseManifest";
        case Result_GameBadReadForDump: return "SphairaError_GameBadReadForDump";
        case Result_GameEmptyMetaEntries: return "SphairaError_GameEmptyMetaEntries";
        case Result_GameMultipleKeysFound: return "SphairaError_GameMultipleKeysFound";
        case Result_GameNoNspEntriesBuilt: return "SphairaError_GameNoNspEntriesBuilt";
        case Result_KeyMissingNcaKeyArea: return "SphairaError_KeyMissingNcaKeyArea";
        case Result_KeyMissingTitleKek: return "SphairaError_KeyMissingTitleKek";
        case Result_KeyMissingMasterKey: return "SphairaError_KeyMissingMasterKey";
        case Result_KeyFailedDecyptETicketDeviceKey: return "SphairaError_KeyFailedDecyptETicketDeviceKey";
        case Result_NcaFailedNcaHeaderHashVerify: return "SphairaError_NcaFailedNcaHeaderHashVerify";
        case Result_NcaBadSigKeyGen: return "SphairaError_NcaBadSigKeyGen";
        case Result_GcBadReadForDump: return "SphairaError_GcBadReadForDump";
        case Result_GcEmptyGamecard: return "SphairaError_GcEmptyGamecard";
        case Result_GcBadXciMagic: return "SphairaError_GcBadXciMagic";
        case Result_GcBadXciRomSize: return "SphairaError_GcBadXciRomSize";
        case Result_GcFailedToGetSecurityInfo: return "SphairaError_GcFailedToGetSecurityInfo";
        case Result_GhdlEmptyAsset: return "SphairaError_GhdlEmptyAsset";
        case Result_GhdlFailedToDownloadAsset: return "SphairaError_GhdlFailedToDownloadAsset";
        case Result_GhdlFailedToDownloadAssetJson: return "SphairaError_GhdlFailedToDownloadAssetJson";
        case Result_GhdlUnsafeArchivePath: return "SphairaError_GhdlUnsafeArchivePath";
        case Result_ThemezerFailedToDownloadThemeMeta: return "SphairaError_ThemezerFailedToDownloadThemeMeta";
        case Result_ThemezerFailedToDownloadTheme: return "SphairaError_ThemezerFailedToDownloadTheme";
        case Result_MainFailedToDownloadUpdate: return "SphairaError_MainFailedToDownloadUpdate";
        case Result_MainDownloadedUpdateInvalid: return "SphairaError_MainDownloadedUpdateInvalid";
        case Result_MainFailedToInstallUpdate: return "SphairaError_MainFailedToInstallUpdate";
        case Result_NxVersionsFailedToDownload: return "SphairaError_NxVersionsFailedToDownload";
        case Result_NxVersionsInvalidDatabase: return "SphairaError_NxVersionsInvalidDatabase";
        case Result_UsbDsBadDeviceSpeed: return "SphairaError_UsbDsBadDeviceSpeed";
        case Result_NcaBadMagic: return "SphairaError_NcaBadMagic";
        case Result_NspBadMagic: return "SphairaError_NspBadMagic";
        case Result_XciBadMagic: return "SphairaError_XciBadMagic";
        case Result_XciSecurePartitionNotFound: return "SphairaError_XciSecurePartitionNotFound";
        case Result_EsBadTitleKeyType: return "SphairaError_EsBadTitleKeyType";
        case Result_EsPersonalisedTicketDeviceIdMissmatch: return "SphairaError_EsPersonalisedTicketDeviceIdMissmatch";
        case Result_EsFailedDecryptPersonalisedTicket: return "SphairaError_EsFailedDecryptPersonalisedTicket";
        case Result_EsBadDecryptedPersonalisedTicketSize: return "SphairaError_EsBadDecryptedPersonalisedTicketSize";
        case Result_EsInvalidTicketBadRightsId: return "SphairaError_EsInvalidTicketBadRightsId";
        case Result_EsInvalidTicketFromatVersion: return "SphairaError_EsInvalidTicketFromatVersion";
        case Result_EsInvalidTicketKeyType: return "SphairaError_EsInvalidTicketKeyType";
        case Result_EsInvalidTicketKeyRevision: return "SphairaError_EsInvalidTicketKeyRevision";
        case Result_OwoBadArgs: return "SphairaError_OwoBadArgs";
        case Result_UsbCancelled: return "SphairaError_UsbCancelled";
        case Result_UsbBadMagic: return "SphairaError_UsbBadMagic";
        case Result_UsbBadVersion: return "SphairaError_UsbBadVersion";
        case Result_UsbBadCount: return "SphairaError_UsbBadCount";
        case Result_UsbBadBufferAlign: return "SphairaError_UsbBadBufferAlign";
        case Result_UsbBadTransferSize: return "SphairaError_UsbBadTransferSize";
        case Result_UsbEmptyTransferSize: return "SphairaError_UsbEmptyTransferSize";
        case Result_UsbOverflowTransferSize: return "SphairaError_UsbOverflowTransferSize";
        case Result_UsbUploadBadMagic: return "SphairaError_UsbUploadBadMagic";
        case Result_UsbUploadExit: return "SphairaError_UsbUploadExit";
        case Result_UsbUploadBadCount: return "SphairaError_UsbUploadBadCount";
        case Result_UsbUploadBadTransferSize: return "SphairaError_UsbUploadBadTransferSize";
        case Result_UsbUploadBadTotalSize: return "SphairaError_UsbUploadBadTotalSize";
        case Result_UsbUploadBadCommand: return "SphairaError_UsbUploadBadCommand";
        case Result_YatiContainerNotFound: return "SphairaError_YatiContainerNotFound";
        case Result_YatiNcaNotFound: return "SphairaError_YatiNcaNotFound";
        case Result_YatiInvalidNcaReadSize: return "SphairaError_YatiInvalidNcaReadSize";
        case Result_YatiInvalidNcaSigKeyGen: return "SphairaError_YatiInvalidNcaSigKeyGen";
        case Result_YatiInvalidNcaMagic: return "SphairaError_YatiInvalidNcaMagic";
        case Result_YatiInvalidNcaSignature0: return "SphairaError_YatiInvalidNcaSignature0";
        case Result_YatiInvalidNcaSignature1: return "SphairaError_YatiInvalidNcaSignature1";
        case Result_YatiInvalidNcaSha256: return "SphairaError_YatiInvalidNcaSha256";
        case Result_YatiNczSectionNotFound: return "SphairaError_YatiNczSectionNotFound";
        case Result_YatiInvalidNczSectionCount: return "SphairaError_YatiInvalidNczSectionCount";
        case Result_YatiNczBlockNotFound: return "SphairaError_YatiNczBlockNotFound";
        case Result_YatiInvalidNczBlockVersion: return "SphairaError_YatiInvalidNczBlockVersion";
        case Result_YatiInvalidNczBlockType: return "SphairaError_YatiInvalidNczBlockType";
        case Result_YatiInvalidNczBlockTotal: return "SphairaError_YatiInvalidNczBlockTotal";
        case Result_YatiInvalidNczBlockSizeExponent: return "SphairaError_YatiInvalidNczBlockSizeExponent";
        case Result_YatiInvalidNczZstdError: return "SphairaError_YatiInvalidNczZstdError";
        case Result_YatiTicketNotFound: return "SphairaError_YatiTicketNotFound";
        case Result_YatiInvalidTicketBadRightsId: return "SphairaError_YatiInvalidTicketBadRightsId";
        case Result_YatiCertNotFound: return "SphairaError_YatiCertNotFound";
        case Result_YatiNcmDbCorruptHeader: return "SphairaError_YatiNcmDbCorruptHeader";
        case Result_YatiNcmDbCorruptInfos: return "SphairaError_YatiNcmDbCorruptInfos";

        case Result_NszFailedCreateCctx: return "SphairaError_NszFailedCreateCctx";
        case Result_NszFailedSetCompressionLevel: return "SphairaError_NszFailedSetCompressionLevel";
        case Result_NszFailedSetThreadCount: return "SphairaError_NszFailedSetThreadCount";
        case Result_NszFailedSetLongDistanceMode: return "SphairaError_NszFailedSetLongDistanceMode";
        case Result_NszFailedResetCctx: return "SphairaError_NszFailedResetCctx";
        case Result_NszFailedCompress2: return "SphairaError_NszFailedCompress2";
        case Result_NszFailedCompressStream2: return "SphairaError_NszFailedCompressStream2";
        case Result_NszTooManyBlocks: return "SphairaError_NszTooManyBlocks";
        case Result_NszMissingBlocks: return "SphairaError_NszMissingBlocks";
        case Result_MspMissingManifest: return "SphairaError_MspMissingManifest";
        case Result_MspInvalidManifest: return "SphairaError_MspInvalidManifest";
        case Result_MspInvalidTitleId: return "SphairaError_MspInvalidTitleId";
        case Result_MspInvalidVersion: return "SphairaError_MspInvalidVersion";
        case Result_MspInvalidPatchset: return "SphairaError_MspInvalidPatchset";
        case Result_MspInvalidEntry: return "SphairaError_MspInvalidEntry";
        case Result_MspDuplicateEntry: return "SphairaError_MspDuplicateEntry";
        case Result_MspNoPayload: return "SphairaError_MspNoPayload";
    }

    return "";
}

const char* SimpleReason(Result code) {
    if(auto reason=nexus::presentation::ContentReason(R_VALUE(code)))return reason;
    switch(code){
    case FsError_PathNotFound: return "The file or folder could not be found. Check that the correct drive is connected, then refresh the list."_nx;
    case FsError_PathAlreadyExists: return "A file with this name already exists. Check the existing file before trying again."_nx;
    case FsError_TargetLocked: case SvcError_Busy: return "The file or storage is being used by another operation. Wait for it to finish before trying again."_nx;
    case FsError_UsableSpaceNotEnoughMmcUser: case FsError_UsableSpaceNotEnoughSdCard: return "There is not enough free space in the chosen storage. Choose another destination or free up space before trying again."_nx;
    case SvcError_OutOfMemory: return "The app ran out of available memory. Close it before trying again. Use the standalone app or full-memory homebrew mode, not Album."_nx;
    case SvcError_TimedOut: return "The system took too long to respond. Keep the drive connected until any activity has finished."_nx;
    case SvcError_Cancelled: case Result_TransferCancelled: case Result_FsLoadingCancelled: case Result_UsbCancelled: return "The operation was cancelled. If it had already started, some work may be incomplete."_nx;
    case FsError_TooLongPath: case Result_FsNewPathTooLarge: return "The file or folder path is too long. Use a shorter name or move it closer to the drive's main folder."_nx;
    case FsError_InvalidCharacter: return "The file or folder name contains a character the system cannot use. Rename it and try again."_nx;
    case Result_FsReadOnly: case NcmError_WriteToReadOnlyContentStorage: return "The storage is read-only. Check its write-protection setting before making changes."_nx;
    case Result_FsNotActive: case Result_FsFsNotActive: return "The storage is not available. Check the connection, then reopen it from the main menu."_nx;
    case Result_FsStdioFailedToRead: return "The app could not read the file. Check the drive connection and try again when the drive is ready."_nx;
    case Result_FsStdioFailedToWrite: case Result_FsStdioFailedToFlush: return "The app could not finish saving to the drive. Keep it connected; the operation may be incomplete. Check free space and write protection."_nx;
    case Result_NspInvalidHeader: case Result_XciInvalidHeader: case Result_NspBadMagic: case Result_XciBadMagic: return "This install file is incomplete or is not a supported package. Check the original file before retrying."_nx;
    case Result_NroBadMagic: case Result_NroBadSize: return "This homebrew app file is incomplete or is not a supported NRO. Check the original file before retrying."_nx;
    case Result_YatiInvalidNcaSha256: return "Game data is incomplete, has an unexpected size, or differs from the bytes expected for this operation. Check the install details for the affected file."_nx;
    case Result_NcaFailedNcaHeaderHashVerify: return "The game header failed its signature check. For a trusted rebuilt package, open Install games and enable Allow modified game headers before installing or linking a network game through microSD."_nx;
    case Result_KeyMissingNcaKeyArea: case Result_KeyMissingTitleKek: case Result_KeyMissingMasterKey: return "The app is missing information needed to read this content. Check your private setup and original game installation. Never share keys in a support log."_nx;
    default: return nullptr;
    }
}

} // namespace

ErrorBox::ErrorBox(const std::string& message) : m_message{message} {
    log_write("[ERROR] %s\n", m_message.c_str());
    m_message=nexus::presentation::Message(nullptr,message);

    m_pos = {180,80,920,560};

    SetAction(Button::A, Action{[this](){
        SetPop();
    }});
    SetAction(Button::B, Action{[this](){SetPop();}});

    SetAction(Button::UP,Action{[this]{m_message_scroll.ScrollBy(-66);}});
    SetAction(Button::DOWN,Action{[this]{m_message_scroll.ScrollBy(66);}});
    App::PlaySoundEffect(SoundEffect::Error);
}

ErrorBox::ErrorBox(Result code, const std::string& message) : ErrorBox{message} {
    auto code_module = std::to_string(R_MODULE(code));
    if (auto str = GetModule(code)) {
        code_module += " (" + std::string(str) + ")";
    }
    log_write("[ERROR] Code: 0x%X Module: %s Description: %u Symbol: %s\n", R_VALUE(code), code_module.c_str(), R_DESCRIPTION(code),GetCodeMessage(code));
    m_message=nexus::presentation::Message(SimpleReason(code),message);
}

auto ErrorBox::Update(Controller* controller, TouchInfo* touch) -> void {
    Widget::Update(controller, touch);
    if(!touch->is_clicked)return;
    if(touch->in_range({m_pos.x+32,m_pos.y+m_pos.h-86,m_pos.w-64,54}))SetPop();
}

auto ErrorBox::Draw(NVGcontext* vg, Theme* theme) -> void {
    gfx::dimBackground(vg);
    nexusdialog::Panel(vg,m_pos);
    const float x=m_pos.x+32,y=m_pos.y,w=m_pos.w-64;
    nexusdialog::Brand(vg,x,y+26,"/  HELP");
    // Scroll long diagnostics at a readable size while the Close button stays fixed.
    m_message_scroll.Draw(vg,{x,y+86,w,332},m_message.c_str(),22);
    gfx::drawText(vg,x,y+433,16,nexusdialog::Muted(),"Technical details: config/nexusmanager/log.txt"_nx);
    const auto close_label=std::string(gfx::getButton(Button::A))+"  Close"_nx;
    nexusdialog::Button(vg,{x,y+m_pos.h-86,w,54},close_label.c_str(),true);
}

} // namespace sphaira::ui
