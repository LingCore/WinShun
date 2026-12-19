#pragma once

// A file as another program holds it that lets nobody read it meanwhile
// (antivirus, a backup, a sync drive), until this goes or let() is called.

#include <QDir>
#include <QString>

#include <windows.h>

class FileHold {
public:
    explicit FileHold(const QString& path)
        : m_file(::CreateFileW(QDir::toNativeSeparators(path).toStdWString().c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING,
              FILE_ATTRIBUTE_NORMAL, nullptr))
    {
    }
    FileHold(const FileHold&) = delete;
    FileHold& operator=(const FileHold&) = delete;
    ~FileHold() { let(); }

    bool held() const { return m_file != INVALID_HANDLE_VALUE; }
    void let()
    {
        if (held())
            ::CloseHandle(m_file);
        m_file = INVALID_HANDLE_VALUE;
    }

private:
    HANDLE m_file;
};
