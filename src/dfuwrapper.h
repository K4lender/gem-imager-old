/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (C) 2024 Raspberry Pi Ltd
 */

#ifndef DFUWRAPPER_H
#define DFUWRAPPER_H

#include <QString>
#include <QObject>
#include <functional>

// Forward declarations for dfu-util types
struct dfu_if;
struct dfu_file;
struct libusb_context;

/**
 * @brief Low-level DFU wrapper for TI J7 devices
 * 
 * This class provides a Qt-friendly wrapper around dfu-util library
 * for communicating with TI AM62x/J7 devices in DFU mode.
 * 
 * Typical usage:
 *   1. initialize() - Start libusb
 *   2. findDevice() - Locate DFU device with specific alt setting
 *   3. downloadFile() - Send bootloader/image files
 *   4. cleanup() - Release resources
 */
class DfuWrapper : public QObject
{
    Q_OBJECT

public:
    // TI J7 Device IDs (AM62x, etc.)
    static constexpr int TI_VENDOR_ID = 0x0451;
    static constexpr int TI_PRODUCT_ID = 0x6165;
    
    // Alt setting names for TI J7 DFU
    static constexpr const char* ALT_BOOTLOADER = "bootloader";
    static constexpr const char* ALT_TISPL = "tispl.bin";
    static constexpr const char* ALT_UBOOT = "u-boot.img";
    static constexpr const char* ALT_RAWEMMC = "rawemmc";

    // Progress callback type
    using ProgressCallback = std::function<void(qint64 sent, qint64 total)>;

    explicit DfuWrapper(QObject *parent = nullptr);
    ~DfuWrapper();

    // Initialize libusb and DFU
    bool initialize();
    
    // Find DFU devices
    bool findDevice(int vendorId, int productId, const QString &altSettingName);
    
    // Download file to device
    bool downloadFile(const QString &filePath, const QString &altSettingName, bool resetAfter = true);
    
    // Download file with progress callback
    bool downloadFile(const QString &filePath, const QString &altSettingName, 
                     ProgressCallback progressCb, bool resetAfter = true);
    
    // List available DFU devices
    QString listDevices();
    
    // Get last error message
    QString lastError() const { return _lastError; }
    
    // Cleanup
    void cleanup();

signals:
    void progress(int percentage, QString message);
    void statusMessage(QString message);

private:
    struct libusb_context *usbContext;
    struct dfu_if *dfuDevice;
    bool initialized;
    QString _lastError;
    
    // Helper functions
    bool openFile(const QString &filePath, struct dfu_file **file);
    void closeFile(struct dfu_file *file);
    int getTransferSize();
    void setError(const QString &msg);
};

#endif // DFUWRAPPER_H
