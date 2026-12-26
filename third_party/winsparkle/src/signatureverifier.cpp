/*
 *  This file is part of WinSparkle (https://winsparkle.org)
 *
 *  Copyright (C) 2017-2020 Ihor Dutchak
 *
 *  Permission is hereby granted, free of charge, to any person obtaining a
 *  copy of this software and associated documentation files (the "Software"),
 *  to deal in the Software without restriction, including without limitation
 *  the rights to use, copy, modify, merge, publish, distribute, sublicense,
 *  and/or sell copies of the Software, and to permit persons to whom the
 *  Software is furnished to do so, subject to the following conditions:
 *
 *  The above copyright notice and this permission notice shall be included in
 *  all copies or substantial portions of the Software.
 *
 *  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 *  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 *  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 *  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 *  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 *  FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
 *  DEALINGS IN THE SOFTWARE.
 *
 */

#include "signatureverifier.h"

#include "error.h"
#include "settings.h"
#include "utils.h"

#include <ed25519.h>

#include <stdexcept>
#include <vector>

#include <windows.h>
#include <wincrypt.h>

#ifdef _MSC_VER
#pragma comment(lib, "crypt32.lib")
#endif

namespace winsparkle
{

namespace
{

class CFile
{
    FILE *f;
    CFile(const CFile &);
    CFile &operator=(const CFile &);
public:
    CFile(FILE *file): f(file) {}

    operator FILE*()
    {
        return f;
    }

    ~CFile()
    {
        if (f)
            fclose(f);
    }
};

std::string Base64ToBin(const std::string &base64)
{
    DWORD nDestinationSize = 0;
    std::string bin;

    bool ok = false;

    if (CryptStringToBinaryA(&base64[0], (DWORD)base64.size(), CRYPT_STRING_BASE64, NULL, &nDestinationSize, NULL, NULL))
    {
        bin.resize(nDestinationSize);
        if (CryptStringToBinaryA(&base64[0], (DWORD)base64.size(), CRYPT_STRING_BASE64, (BYTE *)&bin[0], &nDestinationSize, NULL, NULL))
        {
            ok = true;
        }
    }

    if (!ok)
        throw std::runtime_error("Failed to decode base64 string");

    return bin;
}

} // anonynous

void SignatureVerifier::VerifyEdDSAPubKey(const std::string& pubkey_base64)
{
    const std::string pubkey = Base64ToBin(pubkey_base64);
    if (pubkey.size() != 32)
    {
        throw BadSignatureException("Invalid public key size.");
    }
}

void SignatureVerifier::VerifyEdDSASignatureValid(const std::wstring& filename, const std::string& signature_base64)
{
    if (signature_base64.size() == 0)
        throw BadSignatureException("Missing EdDSA signature!");

    CFile f(_wfopen(filename.c_str(), L"rb"));
    if (!f || ferror(f))
        throw std::runtime_error(WideToAnsi(L"Failed to read file " + filename));

    fseek(f, 0, SEEK_END);
    long lsize = ftell(f);
    if (lsize < 0)
        throw std::runtime_error(WideToAnsi(L"Failed to read file " + filename));
    size_t size = static_cast<size_t>(lsize);
    rewind(f);

    std::vector<unsigned char> payload(size);
    size_t bytes_read = fread(payload.data(), 1, (size_t)size, f);
    if (bytes_read != size || ferror(f))
        throw std::runtime_error(WideToAnsi(L"Failed to read file " + filename));

    const std::string signature = Base64ToBin(signature_base64);
    if (signature.size() != 64)
    {
        throw BadSignatureException("Invalid signature size.");
    }

    const std::string pubkey = Base64ToBin(Settings::GetEdDSAPubKey());
    if (pubkey.size() != 32)
    {
        throw BadSignatureException("Invalid public key size.");
    }

    int result = ed25519_verify(reinterpret_cast<const unsigned char*>(signature.data()),
                                payload.data(),
                                payload.size(),
                                reinterpret_cast<const unsigned char*>(pubkey.data()));
    if (result != 1)
        throw BadSignatureException();
}

} // namespace winsparkle
