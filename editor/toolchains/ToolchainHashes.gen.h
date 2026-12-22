// Written by tools/toolchains/gen_toolchain_hashes.py from tools/toolchains/*.json: do not edit. The pinned
// archives of the toolchains the editor installs, and where each hash came from is in those files
// (docs/specs/S102-prebuilt-engine-library.md R8, R18; docs/specs/S103-android-compile-in-editor.md R1).
#pragma once

#include "toolchains/ToolchainPins.h"

namespace jasperengine::editor::toolchains::pins {

inline constexpr const char* JDK_VERSION = "21.0.13.1+2";
inline constexpr const char* GRADLE_VERSION = "9.6.0";
inline constexpr const char* GRADLE_DISTRIBUTION_URL = "https://services.gradle.org/distributions/gradle-9.6.0-all.zip";
inline constexpr const char* EMSDK_VERSION = "6.0.10";
inline constexpr const char* EMSDK_RELEASES_HASH = "666337b525e673e769121856d175f6f52b8ead64";
inline constexpr const char* LINUX_TOOLCHAIN_NAME = "linux-x64-clang-23.1.6-r1";
inline constexpr const char* LINUX_LLVM_VERSION = "23.1.6";
inline constexpr const char* LINUX_TOOLCHAIN_REVISION = "r1";

inline const PinnedArchive ARCHIVES[] = {
    {"jdk", "21.0.13.1+2", "", "linux-arm64", "https://github.com/adoptium/temurin21-binaries/releases/download/jdk-21.0.13.1%2B2/OpenJDK21U-jdk_aarch64_linux_hotspot_21.0.13.1_2.tar.gz", "8c72816a6b308842d5ed1f13e5826b69c567da4784f7238d7e800efa71fe54b1", 206031041ull, "jdk-21.0.13.1+2", ""},
    {"jdk", "21.0.13.1+2", "", "linux-x64", "https://github.com/adoptium/temurin21-binaries/releases/download/jdk-21.0.13.1%2B2/OpenJDK21U-jdk_x64_linux_hotspot_21.0.13.1_2.tar.gz", "bb8a93f9ae6e7a693b2b721e85dbeff26ae1a77447985a8d7afcdd9c7cf6222e", 207869899ull, "jdk-21.0.13.1+2", ""},
    {"jdk", "21.0.13.1+2", "", "macos-arm64", "https://github.com/adoptium/temurin21-binaries/releases/download/jdk-21.0.13.1%2B2/OpenJDK21U-jdk_aarch64_mac_hotspot_21.0.13.1_2.tar.gz", "48067f2b7c958ed104a9d8a5749be7d25220b0a356b4d2d1bcfaab3e16ad0b14", 199772678ull, "jdk-21.0.13.1+2", ""},
    {"jdk", "21.0.13.1+2", "", "macos-x64", "https://github.com/adoptium/temurin21-binaries/releases/download/jdk-21.0.13.1%2B2/OpenJDK21U-jdk_x64_mac_hotspot_21.0.13.1_2.tar.gz", "1b5eff1741bb83d32e2e19aade71452bb42e40f047c01d3e178d438304c9a26d", 193986883ull, "jdk-21.0.13.1+2", ""},
    {"jdk", "21.0.13.1+2", "", "windows-x64", "https://github.com/adoptium/temurin21-binaries/releases/download/jdk-21.0.13.1%2B2/OpenJDK21U-jdk_x64_windows_hotspot_21.0.13.1_2.zip", "bbebea1469996b276683c9299c227b294f85c847039c82633218186a4ad4fbf2", 205447663ull, "jdk-21.0.13.1+2", ""},
    {"android-cmdline-tools", "cmdline-tools;23.0", "", "linux-x64", "https://dl.google.com/android/repository/commandlinetools-linux-16111833_latest.zip", "0877a1d048fe4a24efe2eff536ca4223f7adeb58648bb81909d33c446918cfa8", 181052239ull, "cmdline-tools", ""},
    {"android-cmdline-tools", "cmdline-tools;23.0", "", "macos-arm64", "https://dl.google.com/android/repository/commandlinetools-mac_arm64-16111833_latest.zip", "58da8f215781cc0208743e88b65ae259780c55e7eb40e50373d377cf369232d6", 155384151ull, "cmdline-tools", ""},
    {"android-cmdline-tools", "cmdline-tools;23.0", "", "macos-x64", "https://dl.google.com/android/repository/commandlinetools-mac_x86_64-16111833_latest.zip", "7e601c04e7173754b3d051a87bb4c3a8243c65a9d7bfa9356ed6499fb8953fa3", 155582504ull, "cmdline-tools", ""},
    {"android-cmdline-tools", "cmdline-tools;23.0", "", "windows-x64", "https://dl.google.com/android/repository/commandlinetools-win-16111833_latest.zip", "e5885e2e59038c0778a85fc19f01de7ce7c567c105553f7617b936b1e0e87b2b", 154957218ull, "cmdline-tools", ""},
    {"android-build-tools", "build-tools;35.0.0", "", "linux-x64", "https://dl.google.com/android/repository/build-tools_r35_linux.zip", "bd3a4966912eb8b30ed0d00b0cda6b6543b949d5ffe00bea54c04c81e1561d88", 61958799ull, "android-15", ""},
    {"android-build-tools", "build-tools;35.0.0", "", "macos-arm64", "https://dl.google.com/android/repository/build-tools_r35_macosx.zip", "530cdbd1ec315e1477624d7ed2f0f2962108d69f36eddba5894cef9ea2cedb48", 76857898ull, "android-15", ""},
    {"android-build-tools", "build-tools;35.0.0", "", "macos-x64", "https://dl.google.com/android/repository/build-tools_r35_macosx.zip", "530cdbd1ec315e1477624d7ed2f0f2962108d69f36eddba5894cef9ea2cedb48", 76857898ull, "android-15", ""},
    {"android-build-tools", "build-tools;35.0.0", "", "windows-x64", "https://dl.google.com/android/repository/build-tools_r35_windows.zip", "5753c679a1b90bcf6fbc9945a2ce39dfb9e74f1df0831a1e1866ae5b594326f0", 59878107ull, "android-15", ""},
    {"android-platform", "platforms;android-34", "", "any", "https://dl.google.com/android/repository/platform-34-ext7_r03.zip", "16fdb74c55e59ae3ef52def135aec713508467bd56d7dabcd8c9be31fa8b20f3", 63180081ull, "android-34", ""},
    {"android-platform", "platforms;android-35", "", "any", "https://dl.google.com/android/repository/platform-35_r02.zip", "0988cacad01b38a18a47bac14a0695f246bc76c1b06c0eeb8eb0dc825ab0c8e0", 64273788ull, "android-35", ""},
    {"android-platform", "platforms;android-36", "", "any", "https://dl.google.com/android/repository/platform-36_r02.zip", "37607369a28c5b640b3a7998868d45898ebcb777565a0e85f9acf36f29631d2e", 65878410ull, "android-36", ""},
    {"android-ndk", "ndk;28.2.13676358", "", "linux-x64", "https://dl.google.com/android/repository/android-ndk-r28c-linux.zip", "dfb20d396df28ca02a8c708314b814a4d961dc9074f9a161932746f815aa552f", 722261334ull, "android-ndk-r28c", ""},
    {"android-ndk", "ndk;28.2.13676358", "", "macos-arm64", "https://dl.google.com/android/repository/android-ndk-r28c-darwin.zip", "0d4599e8bbf1a1668a0d51a541729b2246360f350018a2081d0b302dbb594f2a", 952495160ull, "android-ndk-r28c", ""},
    {"android-ndk", "ndk;28.2.13676358", "", "macos-x64", "https://dl.google.com/android/repository/android-ndk-r28c-darwin.zip", "0d4599e8bbf1a1668a0d51a541729b2246360f350018a2081d0b302dbb594f2a", 952495160ull, "android-ndk-r28c", ""},
    {"android-ndk", "ndk;28.2.13676358", "", "windows-x64", "https://dl.google.com/android/repository/android-ndk-r28c-windows.zip", "6bec98ac2354d8a919760889a1a41d020132e5e8cfa1b1fe51610a72c36a466b", 748118221ull, "android-ndk-r28c", ""},
    {"android-cmake", "cmake;3.22.1", "", "linux-x64", "https://dl.google.com/android/repository/cmake-3.22.1-linux.zip", "9196644852a978012caf7a4067ba1898debf6cc204c3341562771e31080d6869", 22308647ull, "", ""},
    {"android-cmake", "cmake;3.22.1", "", "macos-arm64", "https://dl.google.com/android/repository/cmake-3.22.1-darwin.zip", "c25d4072e70bbae1bfb0483a85c9237e4c7ceebfd67fe77bbe87d79571f0394f", 38223266ull, "", ""},
    {"android-cmake", "cmake;3.22.1", "", "macos-x64", "https://dl.google.com/android/repository/cmake-3.22.1-darwin.zip", "c25d4072e70bbae1bfb0483a85c9237e4c7ceebfd67fe77bbe87d79571f0394f", 38223266ull, "", ""},
    {"android-cmake", "cmake;3.22.1", "", "windows-x64", "https://dl.google.com/android/repository/cmake-3.22.1-windows.zip", "c9a9d568452a20cf27d703cb21ef9529dd67bda6be048c4d4b884acb3ac3a2b8", 16116742ull, "", ""},
    {"gradle", "9.6.0", "", "any", "https://services.gradle.org/distributions/gradle-9.6.0-all.zip", "87a2216cc1f9122192d4e0fe905ffdf1b4c72cff797e9f733b174e157cadd396", 239612728ull, "", "gradle-9.6.0-all/dixtgvkfpkd48f03qv19we908"},
    {"emsdk", "6.0.10", "emsdk", "any", "https://github.com/emscripten-core/emsdk/archive/refs/tags/6.0.10.zip", "2e9327441cd8734a26a12938051655f343dc38245deedae156223fe908a069fc", 211021ull, "emsdk-6.0.10", ""},
    {"emsdk", "6.0.10", "wasm-binaries", "linux-x64", "https://storage.googleapis.com/webassembly/emscripten-releases-builds/linux/666337b525e673e769121856d175f6f52b8ead64/wasm-binaries.tar.xz", "a51dd2829bdf725d268974728e032533b106ea01cb482a62288ec12627a7abbe", 299612332ull, "", "666337b525e673e769121856d175f6f52b8ead64-wasm-binaries.tar.xz"},
    {"emsdk", "6.0.10", "wasm-binaries", "macos-x64", "https://storage.googleapis.com/webassembly/emscripten-releases-builds/mac/666337b525e673e769121856d175f6f52b8ead64/wasm-binaries.tar.xz", "8944f69fe334d1b0c470cc37b4fbeb90260c37c4377a9d5c687ce3d8ff1e44fb", 265427748ull, "", "666337b525e673e769121856d175f6f52b8ead64-wasm-binaries.tar.xz"},
    {"emsdk", "6.0.10", "wasm-binaries", "macos-arm64", "https://storage.googleapis.com/webassembly/emscripten-releases-builds/mac/666337b525e673e769121856d175f6f52b8ead64/wasm-binaries-arm64.tar.xz", "084896c728d82e44d7aa54afc4a7bf64031dda83f3a4c47ee3164cece247cd76", 276811332ull, "", "666337b525e673e769121856d175f6f52b8ead64-wasm-binaries-arm64.tar.xz"},
    {"emsdk", "6.0.10", "wasm-binaries", "windows-x64", "https://storage.googleapis.com/webassembly/emscripten-releases-builds/win/666337b525e673e769121856d175f6f52b8ead64/wasm-binaries.zip", "6de0bf6bad8214a89dedafb5db3cdcfbdf8c395e421ba257e83cb21b77030931", 694333386ull, "", "666337b525e673e769121856d175f6f52b8ead64-wasm-binaries.zip"},
    {"emsdk", "6.0.10", "node", "linux-x64", "https://storage.googleapis.com/webassembly/emscripten-releases-builds/deps/node-v24.19.0-linux-x64.tar.xz", "14b342e71204f811bde6153be8e04b62aef63c236fef92b55f9c83154b409647", 31633904ull, "", "node-v24.19.0-linux-x64.tar.xz"},
    {"emsdk", "6.0.10", "node", "macos-x64", "https://storage.googleapis.com/webassembly/emscripten-releases-builds/deps/node-v24.19.0-darwin-x64.tar.gz", "d1b5e999db158c62fe8f7267a4476b035d8bd93b1a605bac24a3f0dd166e3316", 53439583ull, "", "node-v24.19.0-darwin-x64.tar.gz"},
    {"emsdk", "6.0.10", "node", "macos-arm64", "https://storage.googleapis.com/webassembly/emscripten-releases-builds/deps/node-v24.19.0-darwin-arm64.tar.gz", "8294b7aa9b03997481c06babf1e8b270c859358f27da57a11509afe537ac381d", 52234372ull, "", "node-v24.19.0-darwin-arm64.tar.gz"},
    {"emsdk", "6.0.10", "node", "windows-x64", "https://storage.googleapis.com/webassembly/emscripten-releases-builds/deps/node-v24.19.0-win-x64.zip", "57f71ab3652e797d84acddc79c81cc9ff1c6ddb2a1974cdb83f00fee9bff4c73", 37304352ull, "", "node-v24.19.0-win-x64.zip"},
    {"emsdk", "6.0.10", "python", "macos-x64", "https://storage.googleapis.com/webassembly/emscripten-releases-builds/deps/python-3.13.3-0-macos-x86_64.tar.gz", "d3f30e1b78354d6f74fae951175dc2bd22b386aafeab13edd6ac7c9613b0d33c", 43704726ull, "python-3.13.3-0", "python-3.13.3-0-macos-x86_64.tar.gz"},
    {"emsdk", "6.0.10", "python", "macos-arm64", "https://storage.googleapis.com/webassembly/emscripten-releases-builds/deps/python-3.13.3-0-macos-arm64.tar.gz", "2b0899d7ade9463b0c909ef23aeea27546a4f412637998d817a49718bc2bac19", 44280478ull, "python-3.13.3-0", "python-3.13.3-0-macos-arm64.tar.gz"},
    {"emsdk", "6.0.10", "python", "windows-x64", "https://storage.googleapis.com/webassembly/emscripten-releases-builds/deps/python-3.13.3-0-win-amd64.zip", "6fe7a540c6b8b185780467cf7495e884ee62316ec4abb19e1c735b8a77c62465", 29736374ull, "", "python-3.13.3-0-win-amd64.zip"},
    {"linux-clang", "linux-x64-clang-23.1.6-r1", "toolchain", "linux-x64", "https://github.com/Arakuma-Studio/JasperEngine/releases/download/toolchain-linux-x64-clang-23.1.6-r1/linux-x64-clang-23.1.6-r1.tar.zst", "34fcb8e20d5ccf63c6fef32609f9403d67b47b6379b2be4bba9cf83d156045da", 141016679ull, "", ""},
    {"linux-clang", "linux-x64-clang-23.1.6-r1", "sysroot", "linux-x64", "https://github.com/Arakuma-Studio/JasperEngine/releases/download/toolchain-linux-x64-clang-23.1.6-r1/linux-x64-sysroot-glibc2.35-r1.tar.zst", "cd23a0e2cc2aaad257e0f1c2772586cc0ed74aec870d0521bc428993e4759467", 24174901ull, "", ""},
};

inline const PinnedSdkPackage SDK_PACKAGES[] = {
    {"android-cmdline-tools", "cmdline-tools;23.0", "cmdline-tools/latest", 0u, "android-sdk-license", R"JE_PIN(  <localPackage path="cmdline-tools;23.0" obsolete="false">
    <type-details xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance" xsi:type="ns5:genericDetailsType" />
    <revision>
      <major>23</major>
      <minor>0</minor>
    </revision>
    <display-name>Android SDK Command-line Tools</display-name>
    <uses-license ref="android-sdk-license" />
  </localPackage>
</ns2:repository>)JE_PIN"},
    {"android-build-tools", "build-tools;35.0.0", "build-tools/35.0.0", 0u, "android-sdk-license", R"JE_PIN(  <localPackage path="build-tools;35.0.0" obsolete="false">
    <type-details xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance" xsi:type="ns5:genericDetailsType" />
    <revision>
      <major>35</major>
      <minor>0</minor>
      <micro>0</micro>
    </revision>
    <display-name>Android SDK Build-Tools 35</display-name>
    <uses-license ref="android-sdk-license" />
  </localPackage>
</ns2:repository>)JE_PIN"},
    {"android-platform", "platforms;android-34", "platforms/android-34", 34u, "android-sdk-license", R"JE_PIN(  <localPackage path="platforms;android-34" obsolete="false">
    <type-details xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance" xsi:type="ns6:platformDetailsType">
      <api-level>34</api-level>
      <codename />
      <extension-level>7</extension-level>
      <base-extension>true</base-extension>
      <layoutlib api="15" />
    </type-details>
    <revision>
      <major>3</major>
    </revision>
    <display-name>Android SDK Platform 34</display-name>
    <uses-license ref="android-sdk-license" />
  </localPackage>
</ns2:repository>)JE_PIN"},
    {"android-platform", "platforms;android-35", "platforms/android-35", 35u, "android-sdk-license", R"JE_PIN(  <localPackage path="platforms;android-35" obsolete="false">
    <type-details xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance" xsi:type="ns6:platformDetailsType">
      <api-level>35</api-level>
      <extension-level>13</extension-level>
      <base-extension>true</base-extension>
      <layoutlib api="15" />
    </type-details>
    <revision>
      <major>2</major>
    </revision>
    <display-name>Android SDK Platform 35</display-name>
    <uses-license ref="android-sdk-license" />
  </localPackage>
</ns2:repository>)JE_PIN"},
    {"android-platform", "platforms;android-36", "platforms/android-36", 36u, "android-sdk-license", R"JE_PIN(  <localPackage path="platforms;android-36" obsolete="false">
    <type-details xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance" xsi:type="ns6:platformDetailsType">
      <api-level>36</api-level>
      <extension-level>17</extension-level>
      <base-extension>true</base-extension>
      <layoutlib api="15" />
    </type-details>
    <revision>
      <major>2</major>
    </revision>
    <display-name>Android SDK Platform 36</display-name>
    <uses-license ref="android-sdk-license" />
  </localPackage>
</ns2:repository>)JE_PIN"},
    {"android-ndk", "ndk;28.2.13676358", "ndk/28.2.13676358", 0u, "android-sdk-license", R"JE_PIN(  <localPackage path="ndk;28.2.13676358" obsolete="false">
    <type-details xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance" xsi:type="ns5:genericDetailsType" />
    <revision>
      <major>28</major>
      <minor>2</minor>
      <micro>13676358</micro>
    </revision>
    <display-name>NDK (Side by side) 28.2.13676358</display-name>
    <uses-license ref="android-sdk-license" />
  </localPackage>
</ns2:repository>)JE_PIN"},
    {"android-cmake", "cmake;3.22.1", "cmake/3.22.1", 0u, "android-sdk-license", R"JE_PIN(  <localPackage path="cmake;3.22.1" obsolete="false">
    <type-details xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance" xsi:type="ns5:genericDetailsType" />
    <revision>
      <major>3</major>
      <minor>22</minor>
      <micro>1</micro>
    </revision>
    <display-name>CMake 3.22.1</display-name>
    <uses-license ref="android-sdk-license" />
  </localPackage>
</ns2:repository>)JE_PIN"},
};

inline const PinnedLicence LICENCES[] = {
    {"android-sdk-license", "24333f8a63b6825ea9c5514f83c2829b004d1fee", R"JE_PIN(Terms and Conditions

This is the Android Software Development Kit License Agreement

1. Introduction

1.1 The Android Software Development Kit (referred to in the License Agreement as the "SDK" and specifically including the Android system files, packaged APIs, and Google APIs add-ons) is licensed to you subject to the terms of the License Agreement. The License Agreement forms a legally binding contract between you and Google in relation to your use of the SDK.

1.2 "Android" means the Android software stack for devices, as made available under the Android Open Source Project, which is located at the following URL: http://source.android.com/, as updated from time to time.

1.3 A "compatible implementation" means any Android device that (i) complies with the Android Compatibility Definition document, which can be found at the Android compatibility website (http://source.android.com/compatibility) and which may be updated from time to time; and (ii) successfully passes the Android Compatibility Test Suite (CTS).

1.4 "Google" means Google Inc., a Delaware corporation with principal place of business at 1600 Amphitheatre Parkway, Mountain View, CA 94043, United States.


2. Accepting the License Agreement

2.1 In order to use the SDK, you must first agree to the License Agreement. You may not use the SDK if you do not accept the License Agreement.

2.2 By clicking to accept, you hereby agree to the terms of the License Agreement.

2.3 You may not use the SDK and may not accept the License Agreement if you are a person barred from receiving the SDK under the laws of the United States or other countries, including the country in which you are resident or from which you use the SDK.

2.4 If you are agreeing to be bound by the License Agreement on behalf of your employer or other entity, you represent and warrant that you have full legal authority to bind your employer or such entity to the License Agreement. If you do not have the requisite authority, you may not accept the License Agreement or use the SDK on behalf of your employer or other entity.


3. SDK License from Google

3.1 Subject to the terms of the License Agreement, Google grants you a limited, worldwide, royalty-free, non-assignable, non-exclusive, and non-sublicensable license to use the SDK solely to develop applications for compatible implementations of Android.

3.2 You may not use this SDK to develop applications for other platforms (including non-compatible implementations of Android) or to develop another SDK. You are of course free to develop applications for other platforms, including non-compatible implementations of Android, provided that this SDK is not used for that purpose.

3.3 You agree that Google or third parties own all legal right, title and interest in and to the SDK, including any Intellectual Property Rights that subsist in the SDK. "Intellectual Property Rights" means any and all rights under patent law, copyright law, trade secret law, trademark law, and any and all other proprietary rights. Google reserves all rights not expressly granted to you.

3.4 You may not use the SDK for any purpose not expressly permitted by the License Agreement.  Except to the extent required by applicable third party licenses, you may not copy (except for backup purposes), modify, adapt, redistribute, decompile, reverse engineer, disassemble, or create derivative works of the SDK or any part of the SDK.

3.5 Use, reproduction and distribution of components of the SDK licensed under an open source software license are governed solely by the terms of that open source software license and not the License Agreement.

3.6 You agree that the form and nature of the SDK that Google provides may change without prior notice to you and that future versions of the SDK may be incompatible with applications developed on previous versions of the SDK. You agree that Google may stop (permanently or temporarily) providing the SDK (or any features within the SDK) to you or to users generally at Google's sole discretion, without prior notice to you.

3.7 Nothing in the License Agreement gives you a right to use any of Google's trade names, trademarks, service marks, logos, domain names, or other distinctive brand features.

3.8 You agree that you will not remove, obscure, or alter any proprietary rights notices (including copyright and trademark notices) that may be affixed to or contained within the SDK.


4. Use of the SDK by You

4.1 Google agrees that it obtains no right, title or interest from you (or your licensors) under the License Agreement in or to any software applications that you develop using the SDK, including any intellectual property rights that subsist in those applications.

4.2 You agree to use the SDK and write applications only for purposes that are permitted by (a) the License Agreement and (b) any applicable law, regulation or generally accepted practices or guidelines in the relevant jurisdictions (including any laws regarding the export of data or software to and from the United States or other relevant countries).

4.3 You agree that if you use the SDK to develop applications for general public users, you will protect the privacy and legal rights of those users. If the users provide you with user names, passwords, or other login information or personal information, you must make the users aware that the information will be available to your application, and you must provide legally adequate privacy notice and protection for those users. If your application stores personal or sensitive information provided by users, it must do so securely. If the user provides your application with Google Account information, your application may only use that information to access the user's Google Account when, and for the limited purposes for which, the user has given you permission to do so.

4.4 You agree that you will not engage in any activity with the SDK, including the development or distribution of an application, that interferes with, disrupts, damages, or accesses in an unauthorized manner the servers, networks, or other properties or services of any third party including, but not limited to, Google or any mobile communications carrier.

4.5 You agree that you are solely responsible for (and that Google has no responsibility to you or to any third party for) any data, content, or resources that you create, transmit or display through Android and/or applications for Android, and for the consequences of your actions (including any loss or damage which Google may suffer) by doing so.

4.6 You agree that you are solely responsible for (and that Google has no responsibility to you or to any third party for) any breach of your obligations under the License Agreement, any applicable third party contract or Terms of Service, or any applicable law or regulation, and for the consequences (including any loss or damage which Google or any third party may suffer) of any such breach.

5. Your Developer Credentials

5.1 You agree that you are responsible for maintaining the confidentiality of any developer credentials that may be issued to you by Google or which you may choose yourself and that you will be solely responsible for all applications that are developed under your developer credentials.

6. Privacy and Information

6.1 In order to continually innovate and improve the SDK, Google may collect certain usage statistics from the software including but not limited to a unique identifier, associated IP address, version number of the software, and information on which tools and/or services in the SDK are being used and how they are being used. Before any of this information is collected, the SDK will notify you and seek your consent. If you withhold consent, the information will not be collected.

6.2 The data collected is examined in the aggregate to improve the SDK and is maintained in accordance with Google's Privacy Policy.


7. Third Party Applications

7.1 If you use the SDK to run applica)JE_PIN"
R"JE_PIN(tions developed by a third party or that access data, content or resources provided by a third party, you agree that Google is not responsible for those applications, data, content, or resources. You understand that all data, content or resources which you may access through such third party applications are the sole responsibility of the person from which they originated and that Google is not liable for any loss or damage that you may experience as a result of the use or access of any of those third party applications, data, content, or resources.

7.2 You should be aware the data, content, and resources presented to you through such a third party application may be protected by intellectual property rights which are owned by the providers (or by other persons or companies on their behalf). You may not modify, rent, lease, loan, sell, distribute or create derivative works based on these data, content, or resources (either in whole or in part) unless you have been specifically given permission to do so by the relevant owners.

7.3 You acknowledge that your use of such third party applications, data, content, or resources may be subject to separate terms between you and the relevant third party. In that case, the License Agreement does not affect your legal relationship with these third parties.


8. Using Android APIs

8.1 Google Data APIs

8.1.1 If you use any API to retrieve data from Google, you acknowledge that the data may be protected by intellectual property rights which are owned by Google or those parties that provide the data (or by other persons or companies on their behalf). Your use of any such API may be subject to additional Terms of Service. You may not modify, rent, lease, loan, sell, distribute or create derivative works based on this data (either in whole or in part) unless allowed by the relevant Terms of Service.

8.1.2 If you use any API to retrieve a user's data from Google, you acknowledge and agree that you shall retrieve data only with the user's explicit consent and only when, and for the limited purposes for which, the user has given you permission to do so. If you use the Android Recognition Service API, documented at the following URL: https://developer.android.com/reference/android/speech/RecognitionService, as updated from time to time, you acknowledge that the use of the API is subject to the Data Processing Addendum for Products where Google is a Data Processor, which is located at the following URL: https://privacy.google.com/businesses/gdprprocessorterms/, as updated from time to time. By clicking to accept, you hereby agree to the terms of the Data Processing Addendum for Products where Google is a Data Processor.


9. Terminating the License Agreement

9.1 The License Agreement will continue to apply until terminated by either you or Google as set out below.

9.2 If you want to terminate the License Agreement, you may do so by ceasing your use of the SDK and any relevant developer credentials.

9.3 Google may at any time, terminate the License Agreement with you if:
(A) you have breached any provision of the License Agreement; or
(B) Google is required to do so by law; or
(C) the partner with whom Google offered certain parts of SDK (such as APIs) to you has terminated its relationship with Google or ceased to offer certain parts of the SDK to you; or
(D) Google decides to no longer provide the SDK or certain parts of the SDK to users in the country in which you are resident or from which you use the service, or the provision of the SDK or certain SDK services to you by Google is, in Google's sole discretion, no longer commercially viable.

9.4 When the License Agreement comes to an end, all of the legal rights, obligations and liabilities that you and Google have benefited from, been subject to (or which have accrued over time whilst the License Agreement has been in force) or which are expressed to continue indefinitely, shall be unaffected by this cessation, and the provisions of paragraph 14.7 shall continue to apply to such rights, obligations and liabilities indefinitely.


10. DISCLAIMER OF WARRANTIES

10.1 YOU EXPRESSLY UNDERSTAND AND AGREE THAT YOUR USE OF THE SDK IS AT YOUR SOLE RISK AND THAT THE SDK IS PROVIDED "AS IS" AND "AS AVAILABLE" WITHOUT WARRANTY OF ANY KIND FROM GOOGLE.

10.2 YOUR USE OF THE SDK AND ANY MATERIAL DOWNLOADED OR OTHERWISE OBTAINED THROUGH THE USE OF THE SDK IS AT YOUR OWN DISCRETION AND RISK AND YOU ARE SOLELY RESPONSIBLE FOR ANY DAMAGE TO YOUR COMPUTER SYSTEM OR OTHER DEVICE OR LOSS OF DATA THAT RESULTS FROM SUCH USE.

10.3 GOOGLE FURTHER EXPRESSLY DISCLAIMS ALL WARRANTIES AND CONDITIONS OF ANY KIND, WHETHER EXPRESS OR IMPLIED, INCLUDING, BUT NOT LIMITED TO THE IMPLIED WARRANTIES AND CONDITIONS OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NON-INFRINGEMENT.


11. LIMITATION OF LIABILITY

11.1 YOU EXPRESSLY UNDERSTAND AND AGREE THAT GOOGLE, ITS SUBSIDIARIES AND AFFILIATES, AND ITS LICENSORS SHALL NOT BE LIABLE TO YOU UNDER ANY THEORY OF LIABILITY FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, CONSEQUENTIAL OR EXEMPLARY DAMAGES THAT MAY BE INCURRED BY YOU, INCLUDING ANY LOSS OF DATA, WHETHER OR NOT GOOGLE OR ITS REPRESENTATIVES HAVE BEEN ADVISED OF OR SHOULD HAVE BEEN AWARE OF THE POSSIBILITY OF ANY SUCH LOSSES ARISING.


12. Indemnification

12.1 To the maximum extent permitted by law, you agree to defend, indemnify and hold harmless Google, its affiliates and their respective directors, officers, employees and agents from and against any and all claims, actions, suits or proceedings, as well as any and all losses, liabilities, damages, costs and expenses (including reasonable attorneys fees) arising out of or accruing from (a) your use of the SDK, (b) any application you develop on the SDK that infringes any copyright, trademark, trade secret, trade dress, patent or other intellectual property right of any person or defames any person or violates their rights of publicity or privacy, and (c) any non-compliance by you with the License Agreement.


13. Changes to the License Agreement

13.1 Google may make changes to the License Agreement as it distributes new versions of the SDK. When these changes are made, Google will make a new version of the License Agreement available on the website where the SDK is made available.


14. General Legal Terms

14.1 The License Agreement constitutes the whole legal agreement between you and Google and governs your use of the SDK (excluding any services which Google may provide to you under a separate written agreement), and completely replaces any prior agreements between you and Google in relation to the SDK.

14.2 You agree that if Google does not exercise or enforce any legal right or remedy which is contained in the License Agreement (or which Google has the benefit of under any applicable law), this will not be taken to be a formal waiver of Google's rights and that those rights or remedies will still be available to Google.

14.3 If any court of law, having the jurisdiction to decide on this matter, rules that any provision of the License Agreement is invalid, then that provision will be removed from the License Agreement without affecting the rest of the License Agreement. The remaining provisions of the License Agreement will continue to be valid and enforceable.

14.4 You acknowledge and agree that each member of the group of companies of which Google is the parent shall be third party beneficiaries to the License Agreement and that such other companies shall be entitled to directly enforce, and rely upon, any provision of the License Agreement that confers a benefit on (or rights in favor of) them. Other than this, no other person or company shall be third party beneficiaries to the License Agreement.

14.5 EXPORT RESTRICTIONS. THE SDK IS SUBJECT TO UNITED STATES EXPORT LAWS AND REGULATIONS. YOU MUST COMPLY WITH ALL DOMESTIC AND INTERNATIONAL EXPORT LAWS AND REGULATIONS THAT APPLY TO THE SDK. THESE LAWS INCLUDE RESTRICTI)JE_PIN"
R"JE_PIN(ONS ON DESTINATIONS, END USERS AND END USE.

14.6 The rights granted in the License Agreement may not be assigned or transferred by either you or Google without the prior written approval of the other party. Neither you nor Google shall be permitted to delegate their responsibilities or obligations under the License Agreement without the prior written approval of the other party.

14.7 The License Agreement, and your relationship with Google under the License Agreement, shall be governed by the laws of the State of California without regard to its conflict of laws provisions. You and Google agree to submit to the exclusive jurisdiction of the courts located within the county of Santa Clara, California to resolve any legal matter arising from the License Agreement. Notwithstanding this, you agree that Google shall still be allowed to apply for injunctive remedies (or an equivalent type of urgent legal relief) in any jurisdiction.


January 16, 2019
)JE_PIN"},
};

}
