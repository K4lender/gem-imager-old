/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (C) 2024 Raspberry Pi Ltd
 */

#ifndef DFUTHREAD_H
#define DFUTHREAD_H

#include "downloadextractthread.h"
#include <QString>
#include <QTemporaryFile>
#include <QTemporaryDir>

class DfuThread : public DownloadExtractThread
{
    Q_OBJECT
public:
    explicit DfuThread(const QByteArray &url, const QByteArray &localfilename,
                       const QByteArray &expectedHash, QObject *parent = nullptr);
    ~DfuThread();

    void setTestFilesPath(const QString &path);
    bool isImage() override; // DFU needs temp file

signals:
    void dfuProgress(int percentage, QString statusMsg);

protected:
    void run() override;
    bool _openAndPrepareDevice() override; // Create temp file

private:
    QString _testFilesPath;
    QTemporaryFile *_tempImageFile;
    QTemporaryDir *_bootloaderTempDir;

    bool sendBootloaderFiles();
    bool sendImageToRawemmc();
    bool prepareBootloaderFiles();
};

#endif // DFUTHREAD_H