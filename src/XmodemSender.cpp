/*
 * Copyright 2024-2025 Jay Logue
 * 
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 * 
 *     http://www.apache.org/licenses/LICENSE-2.0
 * 
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "ConsoleAdapter.h"
#include "XmodemSender.h"
#include "xmodem_server.h"

static constexpr char SOH = '\x01';
static constexpr char EOT = '\x04';
static constexpr char ACK = '\x06';
static constexpr char NAK = '\x15';
static constexpr char PAD = '\x1A';

static constexpr size_t kBlockSize = 128;
static constexpr uint64_t kStartTimeoutUS = 60 * 1000000ULL;
static constexpr uint64_t kReplyTimeoutUS = 10 * 1000000ULL;
static constexpr int kMaxRetries = 10;

enum Reply { REPLY_NONE, REPLY_ACK, REPLY_NAK, REPLY_CAN, REPLY_ABORT };

// Wait for a control reply from the receiver, ignoring other characters.
static Reply WaitForReply(Port& uiPort, uint64_t timeoutUS)
{
    uint64_t endTime = time_us_64() + timeoutUS;
    char ch;

    while (time_us_64() < endTime) {
        ActivityLED::UpdateState();

        if (&uiPort == &gHostPort && !gHostPort.IsConnected()) {
            return REPLY_ABORT;
        }

        if (uiPort.TryRead(ch)) {
            switch (ch) {
            case ACK:   return REPLY_ACK;
            case NAK:   return REPLY_NAK;
            case CAN:   return REPLY_CAN;
            default:    break;
            }
        }
    }
    return REPLY_NONE;
}

bool XmodemSend(Port& uiPort, const uint8_t * data, size_t len)
{
    char ch = 0;
    bool useCRC = false;

    uiPort.Write(TITLE_PREFIX "READY TO SEND VIA XMODEM (CTRL+C to cancel)\r\n");

    // Wait for the receiver to start the transfer: 'C' requests CRC mode,
    // NAK requests checksum mode.
    uint64_t endTime = time_us_64() + kStartTimeoutUS;
    while (true) {
        ActivityLED::UpdateState();
        gSCLPort.UpdateState();

        if (time_us_64() >= endTime ||
            (&uiPort == &gHostPort && !gHostPort.IsConnected())) {
            uiPort.Write(TITLE_PREFIX "XMODEM SEND FAILED: No receiver\r\n");
            return false;
        }
        if (!uiPort.TryRead(ch)) {
            continue;
        }
        if (ch == CTRL_C) {
            uiPort.Write(TITLE_PREFIX "XMODEM SEND ABORTED\r\n");
            return false;
        }
        if (ch == 'C') {
            useCRC = true;
            break;
        }
        if (ch == NAK) {
            break;
        }
    }

    uint8_t block = 1;
    bool ok = true;

    for (size_t pos = 0; ok && pos < len; pos += kBlockSize, block++) {
        uint8_t buf[kBlockSize];
        size_t n = MIN(kBlockSize, len - pos);
        memcpy(buf, data + pos, n);
        memset(buf + n, PAD, kBlockSize - n);

        uint16_t crc = 0;
        uint8_t sum = 0;
        for (size_t i = 0; i < kBlockSize; i++) {
            crc = xmodem_server_crc(crc, buf[i]);
            sum = (uint8_t)(sum + buf[i]);
        }

        int retries = 0;
        while (true) {
            uiPort.Write(SOH);
            uiPort.Write((char)block);
            uiPort.Write((char)(uint8_t)~block);
            for (size_t i = 0; i < kBlockSize; i++) {
                uiPort.Write((char)buf[i]);
            }
            if (useCRC) {
                uiPort.Write((char)(crc >> 8));
                uiPort.Write((char)(crc & 0xFF));
            }
            else {
                uiPort.Write((char)sum);
            }
            uiPort.Flush();

            Reply reply = WaitForReply(uiPort, kReplyTimeoutUS);
            if (reply == REPLY_ACK) {
                break;
            }
            if (reply == REPLY_CAN || reply == REPLY_ABORT || ++retries >= kMaxRetries) {
                ok = false;
                break;
            }
        }
    }

    if (ok) {
        ok = false;
        for (int retries = 0; retries < kMaxRetries; retries++) {
            uiPort.Write(EOT);
            uiPort.Flush();
            Reply reply = WaitForReply(uiPort, kReplyTimeoutUS);
            if (reply == REPLY_ACK) {
                ok = true;
                break;
            }
            if (reply == REPLY_CAN || reply == REPLY_ABORT) {
                break;
            }
        }
    }

    if (!ok) {
        uiPort.Write(CAN);
        uiPort.Write(CAN);
    }

    // Give the receiver's transfer program some time to finish, discarding
    // any extraneous characters.
    uint64_t waitEndTime = time_us_64() + 250000;
    while (time_us_64() < waitEndTime) {
        ActivityLED::UpdateState();
        uiPort.TryRead(ch);
    }

    uiPort.Write(ok ? TITLE_PREFIX "XMODEM SEND COMPLETE\r\n"
                    : TITLE_PREFIX "XMODEM SEND FAILED\r\n");
    return ok;
}
