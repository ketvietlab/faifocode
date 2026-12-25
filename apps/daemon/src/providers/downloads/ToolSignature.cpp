#include "providers/downloads/ToolVerify.h"

#include <QFile>

#if defined(Q_OS_MACOS)
#include <QProcess>
#include <QRegularExpression>
#elif defined(Q_OS_WIN)
#include <QDir>

#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
// windows.h comes first: the headers below use its types without including it.
// clang-format off
#include <windows.h>
#include <wincrypt.h>
#include <wintrust.h>
#include <softpub.h>
// clang-format on
#endif

namespace faifocode::daemon::downloads {

#if defined(Q_OS_MACOS)

bool isNativeCode(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const QByteArray magic = file.read(4).toHex();
    // Mach-O of either word size and byte order, and universal files.
    return magic == "cffaedfe" || magic == "cefaedfe" || magic == "feedfacf" ||
           magic == "feedface" || magic == "cafebabe" || magic == "cafebabf";
}

bool signedByAny(const QString& path, const QStringList& signers) {
    static const QRegularExpression team(QStringLiteral("^[A-Z0-9]{10}$"));
    for (const QString& signer : signers) {
        if (!team.match(signer).hasMatch())
            continue;
        QProcess codesign;
        codesign.start(QStringLiteral("/usr/bin/codesign"),
                       {QStringLiteral("--verify"), QStringLiteral("--strict"),
                        QStringLiteral("-R=anchor apple generic and certificate "
                                       "leaf[subject.OU] = \"%1\"")
                            .arg(signer),
                        path});
        if (codesign.waitForFinished(120000) && codesign.exitStatus() == QProcess::NormalExit &&
            codesign.exitCode() == 0)
            return true;
        codesign.kill();
        codesign.waitForFinished(5000);
    }
    return false;
}

#elif defined(Q_OS_WIN)

bool isNativeCode(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) && file.read(2) == "MZ";
}

namespace {

// The publisher of an Authenticode signature Windows trusts, empty otherwise.
QString trustedPublisher(const QString& path) {
    const std::wstring native = QDir::toNativeSeparators(path).toStdWString();
    WINTRUST_FILE_INFO file{};
    file.cbStruct = sizeof(file);
    file.pcwszFilePath = native.c_str();
    WINTRUST_DATA data{};
    data.cbStruct = sizeof(data);
    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_WHOLECHAIN;
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &file;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    GUID policy = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const auto window = static_cast<HWND>(INVALID_HANDLE_VALUE);
    LONG status = WinVerifyTrust(window, &policy, &data);
    // A revocation list that cannot be reached is accepted: the bytes already match the list.
    // A certificate known to be revoked is CERT_E_REVOKED and stays refused.
    if (status == CERT_E_REVOCATION_FAILURE || status == CRYPT_E_REVOCATION_OFFLINE ||
        status == CRYPT_E_NO_REVOCATION_CHECK) {
        data.dwStateAction = WTD_STATEACTION_CLOSE;
        WinVerifyTrust(window, &policy, &data);
        data.fdwRevocationChecks = WTD_REVOKE_NONE;
        data.dwStateAction = WTD_STATEACTION_VERIFY;
        status = WinVerifyTrust(window, &policy, &data);
    }
    QString publisher;
    if (status == ERROR_SUCCESS) {
        if (CRYPT_PROVIDER_DATA* provider = WTHelperProvDataFromStateData(data.hWVTStateData)) {
            CRYPT_PROVIDER_SGNR* signer = WTHelperGetProvSignerFromChain(provider, 0, FALSE, 0);
            if (signer && signer->csCertChain > 0) {
                PCCERT_CONTEXT certificate = signer->pasCertChain[0].pCert;
                const DWORD length = CertGetNameStringW(certificate, CERT_NAME_SIMPLE_DISPLAY_TYPE,
                                                        0, nullptr, nullptr, 0);
                std::vector<wchar_t> name(length);
                CertGetNameStringW(certificate, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr,
                                   name.data(), length);
                publisher = QString::fromWCharArray(name.data());
            }
        }
    }
    data.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(window, &policy, &data);
    return publisher;
}

} // namespace

bool signedByAny(const QString& path, const QStringList& signers) {
    const QString publisher = trustedPublisher(path);
    return !publisher.isEmpty() && signers.contains(publisher);
}

#else

bool isNativeCode(const QString&) { return false; }
bool signedByAny(const QString&, const QStringList&) { return false; }

#endif

} // namespace faifocode::daemon::downloads
