#pragma once

#include "Editor.h"
#include <commdlg.h>
#include <objbase.h>

namespace yiyan {

// Called on a dedicated STA. No path is supplied by a plugin message.
inline DWORD chooseTextFile(bool save, const Words& t, std::filesystem::path& path)
{
    std::wstring name(32768, L'\0');
    if (save)
        name.replace(0, 9, L"yiyan.txt");
    const auto title = winshun::wide(save
        ? t("导出句库", "匯出句庫", "Export lines", "Экспорт фраз")
        : t("追加句子", "附加句子", "Import lines", "Добавление фраз"));
    OPENFILENAMEW dlg{};
    dlg.lStructSize = sizeof dlg;
    dlg.lpstrTitle = title.c_str();
    dlg.lpstrFilter = L"UTF-8 (*.txt)\0*.txt\0";
    dlg.lpstrDefExt = L"txt";
    dlg.lpstrFile = name.data();
    dlg.nMaxFile = static_cast<DWORD>(name.size());
    dlg.Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | OFN_EXPLORER | OFN_DONTADDTORECENT
        | OFN_HIDEREADONLY | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    if (!(save ? GetSaveFileNameW(&dlg) : GetOpenFileNameW(&dlg))) {
        const auto error = CommDlgExtendedError();
        return error ? error : ERROR_CANCELLED;
    }
    path = name.c_str();
    return _wcsicmp(path.extension().c_str(), L".txt") ? ERROR_BAD_FORMAT : ERROR_SUCCESS;
}

inline std::string fileError(const Words& t, DWORD error)
{
    if (error == ERROR_FILE_TOO_LARGE)
        return t("句库太大，请拆分后再导入", "句庫太大，請分割後再匯入", "Split the file into smaller lists", "Разделите файл на части");
    if (error == ERROR_NO_DATA)
        return t("没有可用的句子", "沒有可用的句子", "No lines found", "Нет фраз");
    if (error == ERROR_NO_UNICODE_TRANSLATION || error == ERROR_BAD_FORMAT)
        return t("请选择 UTF-8 编码的 .txt 文件", "請選擇 UTF-8 編碼的 .txt 檔案",
            "Choose a UTF-8 .txt file", "Выберите файл .txt в UTF-8");
    return t("检查文件占用和权限，仍有问题请导出诊断包", "檢查檔案占用與權限，仍有問題請匯出診斷包",
        "Check file permissions and locks. If it persists, export diagnostics.",
        "Проверьте доступ к файлу. При повторе экспортируйте диагностику.") + " (" + std::to_string(error) + ")";
}
} // namespace yiyan
