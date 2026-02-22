/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (C) 2024 Raspberry Pi Ltd
 */

#include "dfuthread.h"
#include "dfuwrapper.h"
#include "config.h"
#include <QFile>
#include <QDir>
#include <QDebug>
#include <QThread>
#include <QCoreApplication>

DfuThread::DfuThread(const QByteArray &url, const QByteArray &localfilename,
                     const QByteArray &expectedHash, QObject *parent)
    : DownloadExtractThread(url, localfilename, expectedHash, parent)
    , _tempImageFile(nullptr)
    , _bootloaderTempDir(nullptr)
{
    // Suppress success signal from parent - we'll emit it after DFU transfer completes
    _suppressSuccessSignal = true;
}

DfuThread::~DfuThread()
{
    if (_tempImageFile)
    {
        _tempImageFile->remove();
        delete _tempImageFile;
    }
    if (_bootloaderTempDir)
    {
        delete _bootloaderTempDir;  // QTemporaryDir auto-removes contents
    }
}

bool DfuThread::isImage()
{
    // DFU needs the extracted image as a regular file, not direct device write
    return true;
}

bool DfuThread::_openAndPrepareDevice()
{
    // For DFU, create a temporary file to store extracted image
    _tempImageFile = new QTemporaryFile();
    _tempImageFile->setAutoRemove(false); // We'll remove it manually
    
    if (!_tempImageFile->open())
    {
        emit error(tr("Failed to create temporary file for DFU image"));
        return false;
    }
    
    qDebug() << "Created temporary file for DFU image:" << _tempImageFile->fileName();
    
    // Update _filename to point to our temp file
    _filename = _tempImageFile->fileName().toLatin1();
    
    // Open the file through parent class's _file member
    _file.setFileName(_tempImageFile->fileName());
    if (!_file.open(QIODevice::ReadWrite | QIODevice::Unbuffered))
    {
        emit error(tr("Failed to open temporary file for DFU image"));
        return false;
    }
    
    _tempImageFile->close(); // Close QTemporaryFile handle, keep QFile open
    
    return true;
}

void DfuThread::setTestFilesPath(const QString &path)
{
    _testFilesPath = path;
}

void DfuThread::run()
{
    emit preparationStatusUpdate(tr("Initializing DFU..."));

    // Step 1: If we have an image URL, download and extract it FIRST (before sending bootloader)
    if (!_url.isEmpty() && _url != "dfu")
    {
        emit dfuProgress(5, tr("Downloading and extracting image..."));
        
        // Call parent class run() to download and extract
        // This will handle: download, extraction, hash verification, caching, and image customization
        DownloadExtractThread::run();

        // Wait for extract thread to complete (download finishes before extraction)
        // The extract thread handles writing to temp file and image customization
        // which includes extracting bootloader files from the image
        qDebug() << "Waiting for extract thread to complete...";
        waitForExtraction();
        qDebug() << "Extract thread completed";

        // Check if download was successful
        if (!_successful)
        {
            return; // Error already emitted by parent
        }

        emit dfuProgress(40, tr("Image downloaded and extracted"));

        // Step 2: Send bootloader files via DFU
        emit dfuProgress(45, tr("Sending bootloader files..."));
        
        if (!sendBootloaderFiles())
        {
            return; // Error already emitted
        }

        emit dfuProgress(75, tr("Bootloader files sent successfully"));

        // Step 3: Wait for device to enter image transfer mode
        emit dfuProgress(77, tr("Waiting for device to enter image transfer mode..."));
        QThread::sleep(10);  // Wait for rawemmc to appear

        // Step 4: Send extracted image to device via DFU rawemmc
        emit dfuProgress(80, tr("Sending image to device..."));
        
        if (!sendImageToRawemmc())
        {
            return; // Error already emitted
        }

        emit dfuProgress(100, tr("System image sent successfully!"));
    }
    else
    {
        // Only bootloader files (no image)
        emit dfuProgress(5, tr("Sending bootloader files..."));
        
        if (!sendBootloaderFiles())
        {
            return; // Error already emitted
        }
        
        emit dfuProgress(100, tr("Bootloader files sent successfully. Device should boot now."));
    }

    QThread::msleep(1000);
    emit success();
}

bool DfuThread::sendBootloaderFiles()
{
    // List of files to send in order
    QStringList files;
    files << "tiboot3.bin" << "tispl.bin" << "u-boot.img";

    // For TI J7 devices, map files to their alt setting names
    QStringList altSettingNames;
    altSettingNames << DfuWrapper::ALT_BOOTLOADER 
                    << DfuWrapper::ALT_TISPL 
                    << DfuWrapper::ALT_UBOOT;

    // Prepare bootloader files - extract from image or use fallback path
    if (!prepareBootloaderFiles())
    {
        return false; // Error already emitted
    }

    // Determine source path for bootloader files
    QString bootloaderPath = _bootloaderTempDir ? _bootloaderTempDir->path() : _testFilesPath;

    // Verify all files exist
    for (const QString &file : files)
    {
        QString filePath = bootloaderPath + "/" + file;
        if (!QFile::exists(filePath))
        {
            emit error(tr("Bootloader file not found: %1").arg(filePath));
            return false;
        }
    }

    int currentProgress = 10;
    int progressPerFile = 40 / files.size(); // 10-50% range

    for (int i = 0; i < files.size(); ++i)
    {
        QString filePath = bootloaderPath + "/" + files[i];

        emit dfuProgress(currentProgress, tr("Sending %1...").arg(files[i]));

        // Create new DFU wrapper for each file (device reconnects between files)
        DfuWrapper *dfu = new DfuWrapper(nullptr);

        if (!dfu->initialize()) {
            emit error(tr("Failed to initialize DFU for %1").arg(files[i]));
            delete dfu;
            return false;
        }

        // Find DFU device with specific alt setting
        if (!dfu->findDevice(DfuWrapper::TI_VENDOR_ID, DfuWrapper::TI_PRODUCT_ID, altSettingNames[i])) {
            emit error(tr("Failed to find DFU device for %1 (alt: %2). %3")
                      .arg(files[i]).arg(altSettingNames[i]).arg(dfu->lastError()));
            delete dfu;
            return false;
        }

        // Download file - Reset after EVERY file transfer
        if (!dfu->downloadFile(filePath, altSettingNames[i], true)) {
            emit error(tr("Failed to download %1").arg(files[i]));
            delete dfu;
            return false;
        }

        // Cleanup this DFU instance
        dfu->cleanup();
        delete dfu;

        currentProgress += progressPerFile;
        emit dfuProgress(currentProgress, tr("%1 sent successfully").arg(files[i]));

        // Wait for device reconnect (except after last file)
        if (i < files.size() - 1)
        {
            emit dfuProgress(currentProgress, tr("Waiting for device to reconnect..."));
            QThread::sleep(5);
        }
    }

    return true;
}

bool DfuThread::sendImageToRawemmc()
{
    emit preparationStatusUpdate(tr("Preparing to send image to device..."));

    // The extracted image is written to _filename by parent class
    QString imagePath = QString::fromLatin1(_filename);

    if (!QFile::exists(imagePath))
    {
        emit error(tr("Extracted image not found: %1").arg(imagePath));
        return false;
    }

    // Create DFU wrapper
    DfuWrapper *dfu = new DfuWrapper(nullptr);

    if (!dfu->initialize()) {
        emit error(tr("Failed to initialize DFU for image transfer"));
        delete dfu;
        return false;
    }

    // Find device with rawemmc alt setting
    if (!dfu->findDevice(DfuWrapper::TI_VENDOR_ID, DfuWrapper::TI_PRODUCT_ID, DfuWrapper::ALT_RAWEMMC)) {
        emit error(tr("Failed to find rawemmc partition on device. %1").arg(dfu->lastError()));
        delete dfu;
        return false;
    }

    emit dfuProgress(80, tr("Sending image to device (this may take several minutes)..."));

    // Download image file and reset device
    if (!dfu->downloadFile(imagePath, DfuWrapper::ALT_RAWEMMC, true)) {
        emit error(tr("Failed to transfer image to device. %1").arg(dfu->lastError()));
        delete dfu;
        return false;
    }

    // Cleanup
    dfu->cleanup();
    delete dfu;

    return true;
}

bool DfuThread::prepareBootloaderFiles()
{
    // List of required bootloader files
    QStringList requiredFiles;
    requiredFiles << "tiboot3.bin" << "tispl.bin" << "u-boot.img";
    
    // First, try to use bootloader files extracted from the image
    QMap<QString, QByteArray> extractedFiles = bootloaderFiles();
    
    if (extractedFiles.size() == requiredFiles.size())
    {
        // All bootloader files were extracted from image - write them to temp directory
        _bootloaderTempDir = new QTemporaryDir();
        if (!_bootloaderTempDir->isValid())
        {
            emit error(tr("Failed to create temporary directory for bootloader files"));
            return false;
        }
        
        qDebug() << "Using bootloader files extracted from image";
        
        for (const QString &fileName : requiredFiles)
        {
            QString filePath = _bootloaderTempDir->path() + "/" + fileName;
            QFile file(filePath);
            if (!file.open(QIODevice::WriteOnly))
            {
                emit error(tr("Failed to write bootloader file: %1").arg(filePath));
                return false;
            }
            file.write(extractedFiles[fileName]);
            file.close();
            qDebug() << "Wrote bootloader file:" << filePath << "(" << extractedFiles[fileName].size() << "bytes)";
        }
        
        return true;
    }
    
    // Fallback: Check if bootloader files exist in the test files path
    if (!_testFilesPath.isEmpty())
    {
        bool allExist = true;
        for (const QString &file : requiredFiles)
        {
            if (!QFile::exists(_testFilesPath + "/" + file))
            {
                allExist = false;
                break;
            }
        }
        
        if (allExist)
        {
            qDebug() << "Using bootloader files from fallback path:" << _testFilesPath;
            return true;  // _bootloaderTempDir stays null, sendBootloaderFiles will use _testFilesPath
        }
    }
    
    // No bootloader files available
    emit error(tr("Bootloader files not found. The image must contain tiboot3.bin, tispl.bin, and u-boot.img in the boot partition."));
    return false;
}
 