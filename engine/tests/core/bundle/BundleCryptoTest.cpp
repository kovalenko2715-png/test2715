// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The cryptography of content bundles (docs/specs/content-bundles.md R27, R51): Ed25519 against
// RFC 8032 section 7.1, XChaCha20 against draft-irtf-cfrg-xchacha-03 appendix A.3.2, the cipher's
// random access, and the derivations' determinism, domain separation and pinned bytes.

#include <gtest/gtest.h>

#include "bundle/BundleCrypto.h"
#include "bundle/BundleSigning.h"
#include "util/Sha256.h"

#include <algorithm>
#include <array>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace BundleCryptoTest_cpp {

using namespace jasperengine;
using namespace jasperengine::bundle;

namespace {

    std::vector<uint8_t> fromHex(std::string_view hex) {
        std::vector<uint8_t> bytes;
        for (size_t i = 0; i + 1 < hex.size(); i += 2) {
            bytes.push_back(static_cast<uint8_t>(std::stoi(std::string(hex.substr(i, 2)), nullptr, 16)));
        }
        return bytes;
    }

    template<size_t N>
    std::array<uint8_t, N> arrayFromHex(std::string_view hex) {
        const std::vector<uint8_t> bytes = fromHex(hex);
        std::array<uint8_t, N> out{};
        EXPECT_EQ(bytes.size(), N) << hex;
        std::copy_n(bytes.begin(), std::min(N, bytes.size()), out.begin());
        return out;
    }

    template<size_t N>
    std::string toHex(const std::array<uint8_t, N>& bytes) {
        static const char digits[] = "0123456789abcdef";
        std::string out;
        for (uint8_t byte : bytes) {
            out += digits[byte >> 4];
            out += digits[byte & 15];
        }
        return out;
    }

    struct Ed25519Vector {
        const char* name;
        const char* seed;
        const char* publicKey;
        const char* message;
        const char* signature;
    };

    // RFC 8032 section 7.1: TEST 1, 2, 3, 1024 and SHA(abc)
    const Ed25519Vector rfc8032Vectors[] = {
        {"TEST 1", "9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60",
         "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", "",
         "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b"},
        {"TEST 2", "4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb",
         "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", "72",
         "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00"},
        {"TEST 3", "c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7",
         "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025", "af82",
         "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a"},
        {"TEST 1024", "f5e5767cf153319517630f226876b86c8160cc583bc013744c6bf255f5cc0ee5",
         "278117fc144c72340f67d0f2316e8386ceffbf2b2428c9c51fef7c597f1d426e",
            "08b8b2b733424243760fe426a4b54908632110a66c2f6591eabd3345e3e4eb98fa6e264bf09efe12ee50f8f54e9f77b1"
            "e355f6c50544e23fb1433ddf73be84d879de7c0046dc4996d9e773f4bc9efe5738829adb26c81b37c93a1b270b20329d"
            "658675fc6ea534e0810a4432826bf58c941efb65d57a338bbd2e26640f89ffbc1a858efcb8550ee3a5e1998bd177e93a"
            "7363c344fe6b199ee5d02e82d522c4feba15452f80288a821a579116ec6dad2b3b310da903401aa62100ab5d1a36553e"
            "06203b33890cc9b832f79ef80560ccb9a39ce767967ed628c6ad573cb116dbefefd75499da96bd68a8a97b928a8bbc10"
            "3b6621fcde2beca1231d206be6cd9ec7aff6f6c94fcd7204ed3455c68c83f4a41da4af2b74ef5c53f1d8ac70bdcb7ed1"
            "85ce81bd84359d44254d95629e9855a94a7c1958d1f8ada5d0532ed8a5aa3fb2d17ba70eb6248e594e1a2297acbbb39d"
            "502f1a8c6eb6f1ce22b3de1a1f40cc24554119a831a9aad6079cad88425de6bde1a9187ebb6092cf67bf2b13fd65f270"
            "88d78b7e883c8759d2c4f5c65adb7553878ad575f9fad878e80a0c9ba63bcbcc2732e69485bbc9c90bfbd62481d9089b"
            "eccf80cfe2df16a2cf65bd92dd597b0707e0917af48bbb75fed413d238f5555a7a569d80c3414a8d0859dc65a46128ba"
            "b27af87a71314f318c782b23ebfe808b82b0ce26401d2e22f04d83d1255dc51addd3b75a2b1ae0784504df543af8969b"
            "e3ea7082ff7fc9888c144da2af58429ec96031dbcad3dad9af0dcbaaaf268cb8fcffead94f3c7ca495e056a9b47acdb7"
            "51fb73e666c6c655ade8297297d07ad1ba5e43f1bca32301651339e22904cc8c42f58c30c04aafdb038dda0847dd988d"
            "cda6f3bfd15c4b4c4525004aa06eeff8ca61783aacec57fb3d1f92b0fe2fd1a85f6724517b65e614ad6808d6f6ee34df"
            "f7310fdc82aebfd904b01e1dc54b2927094b2db68d6f903b68401adebf5a7e08d78ff4ef5d63653a65040cf9bfd4aca7"
            "984a74d37145986780fc0b16ac451649de6188a7dbdf191f64b5fc5e2ab47b57f7f7276cd419c17a3ca8e1b939ae49e4"
            "88acba6b965610b5480109c8b17b80e1b7b750dfc7598d5d5011fd2dcc5600a32ef5b52a1ecc820e308aa342721aac09"
            "43bf6686b64b2579376504ccc493d97e6aed3fb0f9cd71a43dd497f01f17c0e2cb3797aa2a2f256656168e6c496afc5f"
            "b93246f6b1116398a346f1a641f3b041e989f7914f90cc2c7fff357876e506b50d334ba77c225bc307ba537152f3f161"
            "0e4eafe595f6d9d90d11faa933a15ef1369546868a7f3a45a96768d40fd9d03412c091c6315cf4fde7cb68606937380d"
            "b2eaaa707b4c4185c32eddcdd306705e4dc1ffc872eeee475a64dfac86aba41c0618983f8741c5ef68d3a101e8a3b8ca"
            "c60c905c15fc910840b94c00a0b9d0",
            "0aab4c900501b3e24d7cdf4663326a3a87df5e4843b2cbdb67cbf6e460fec350aa5371b1508f9f4528ecea23c436d94b"
            "5e8fcd4f681e30a6ac00a9704a188a03"},
        {"TEST SHA(abc)", "833fe62409237b9d62ec77587520911e9a759cec1d19755b7da901b96dca3d42",
         "ec172b93ad5e563bf4932c70e1245034c35467ef2efd4d64ebf819683467e2bf",
         "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f",
         "dc2a4459e7369633a52b1bf277839a00201009a3efbf3ecb69bea2186c26b58909351fc9ac90b3ecfdfbc7c66431e0303dca179c138ac17ad9bef1177331a704"},
    };

    // draft-irtf-cfrg-xchacha-03 A.3.2: one plaintext, key and nonce, at block counters 0 and 1
    const char* xchachaKey = "808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f";
    const char* xchachaNonce = "404142434445464748494a4b4c4d4e4f5051525354555658";
    const char* xchachaPlaintext =
        "5468652064686f6c65202870726f6e6f756e6365642022646f6c652229206973"
        "20616c736f206b6e6f776e2061732074686520417369617469632077696c6420"
        "646f672c2072656420646f672c20616e642077686973746c696e6720646f672e"
        "2049742069732061626f7574207468652073697a65206f662061204765726d61"
        "6e20736865706865726420627574206c6f6f6b73206d6f7265206c696b652061"
        "206c6f6e672d6c656767656420666f782e205468697320686967686c7920656c"
        "757369766520616e6420736b696c6c6564206a756d70657220697320636c6173"
        "736966696564207769746820776f6c7665732c20636f796f7465732c206a6163"
        "6b616c732c20616e6420666f78657320696e20746865207461786f6e6f6d6963"
        "2066616d696c792043616e696461652e";
    const char* xchachaKeystreamCounter0 =
        "1131ce9a2a20ae0d67c8935c7789fa1025c9e5bb720fb96f11354fb97af0bd9a"
        "adec0863ba60cac8582c48f86cdfc48edd46a48642c5de62ccf11c7b21bf337d"
        "29624b4b1b140ace53740e405b2168540fd7d630c1f536fecd722fc3cddba7f4"
        "cca98cf9e47e5e64d115450f9b125b54449ff76141ca620a1f9cfcab2a1a8a25"
        "5e766a5266b878846120ea64ad99aa479471e63befcbd37cd1c22a221fe46221"
        "5cf32c74895bf505863ccddd48f62916dc6521f1ec50a5ae08903aa259d9bf60"
        "7cd8026fba548604f1b6072d91bc91243a5b845f7fd171b02edc5a0a84cf28dd"
        "241146bc376e3f48df5e7fee1d11048c190a3d3deb0feb64b42d9c6fdeee290f"
        "a0e6ae2c26c0249ea8c181f7e2ffd100cbe5fd3c4f8271d62b15330cb8fdcf00"
        "b3df507ca8c924f7017b7e712d15a2eb";
    const char* xchachaCiphertextCounter0 =
        "4559abba4e48c16102e8bb2c05e6947f50a786de162f9b0b7e592a9b53d0d4e9"
        "8d8d6410d540a1a6375b26d80dace4fab52384c731acbf16a5923c0c48d3575d"
        "4d0d2c673b666faa731061277701093a6bf7a158a8864292a41c48e3a9b4c0da"
        "ece0f8d98d0d7e05b37a307bbb66333164ec9e1b24ea0d6c3ffddcec4f68e744"
        "3056193a03c810e11344ca06d8ed8a2bfb1e8d48cfa6bc0eb4e2464b74814240"
        "7c9f431aee769960e15ba8b96890466ef2457599852385c661f752ce20f9da0c"
        "09ab6b19df74e76a95967446f8d0fd415e7bee2a12a114c20eb5292ae7a349ae"
        "577820d5520a1f3fb62a17ce6a7e68fa7c79111d8860920bc048ef43fe84486c"
        "cb87c25f0ae045f0cce1e7989a9aa220a28bdd4827e751a24a6d5c62d790a663"
        "93b93111c1a55dd7421a10184974c7c5";
    const char* xchachaCiphertextCounter1 =
        "7d0a2e6b7f7c65a236542630294e063b7ab9b555a5d5149aa21e4ae1e4fbce87"
        "ecc8e08a8b5e350abe622b2ffa617b202cfad72032a3037e76ffdcdc4376ee05"
        "3a190d7e46ca1de04144850381b9cb29f051915386b8a710b8ac4d027b8b050f"
        "7cba5854e028d564e453b8a968824173fc16488b8970cac828f11ae53cabd201"
        "12f87107df24ee6183d2274fe4c8b1485534ef2c5fbc1ec24bfc3663efaa08bc"
        "047d29d25043532db8391a8a3d776bf4372a6955827ccb0cdd4af403a7ce4c63"
        "d595c75a43e045f0cce1f29c8b93bd65afc5974922f214a40b7c402cdb91ae73"
        "c0b63615cdad0480680f16515a7ace9d39236464328a37743ffc28f4ddb324f4"
        "d0f5bbdc270c65b1749a6efff1fbaa09536175ccd29fb9e6057b307320d31683"
        "8a9c71f70b5b5907a66f7ea49aadc409";

    StreamCipher draftCipher() {
        return StreamCipher(arrayFromHex<32>(xchachaKey), arrayFromHex<24>(xchachaNonce));
    }

    std::vector<uint8_t> randomBuffer(size_t size, uint32_t seed) {
        std::mt19937 random(seed);
        std::vector<uint8_t> bytes(size);
        for (uint8_t& byte : bytes) {
            byte = static_cast<uint8_t>(random());
        }
        return bytes;
    }

    std::span<const uint8_t> bytesOf(std::string_view text) {
        return {reinterpret_cast<const uint8_t*>(text.data()), text.size()};
    }

}

TEST(BundleCrypto, Ed25519MatchesRfc8032) {
    for (const Ed25519Vector& vector : rfc8032Vectors) {
        const Ed25519Seed seed = arrayFromHex<32>(vector.seed);
        const Ed25519PublicKey publicKey = arrayFromHex<32>(vector.publicKey);
        const std::vector<uint8_t> message = fromHex(vector.message);
        const Ed25519Signature signature = arrayFromHex<64>(vector.signature);
        EXPECT_EQ(toHex(ed25519PublicKey(seed)), vector.publicKey) << vector.name;
        EXPECT_EQ(toHex(ed25519Sign(seed, message)), vector.signature) << vector.name;
        EXPECT_TRUE(ed25519Verify(publicKey, message, signature)) << vector.name;
    }
    // the TEST 1024 message really is 1023 bytes (the multi-block SHA-512 path)
    EXPECT_EQ(fromHex(rfc8032Vectors[3].message).size(), 1023u);
}

TEST(BundleCrypto, Ed25519RefusesTamperedMessageSignatureAndKey) {
    for (const Ed25519Vector& vector : rfc8032Vectors) {
        const Ed25519PublicKey publicKey = arrayFromHex<32>(vector.publicKey);
        const std::vector<uint8_t> message = fromHex(vector.message);
        const Ed25519Signature signature = arrayFromHex<64>(vector.signature);

        std::vector<uint8_t> longer = message;
        longer.push_back(0);
        EXPECT_FALSE(ed25519Verify(publicKey, longer, signature)) << vector.name;
        if (!message.empty()) {
            for (size_t at : {size_t(0), message.size() / 2, message.size() - 1}) {
                std::vector<uint8_t> changed = message;
                changed[at] ^= 0x01;
                EXPECT_FALSE(ed25519Verify(publicKey, changed, signature)) << vector.name << " byte " << at;
            }
        }
        // R (the first half) and S (the second)
        for (size_t at : {size_t(0), size_t(31), size_t(32), size_t(63)}) {
            Ed25519Signature changed = signature;
            changed[at] ^= 0x01;
            EXPECT_FALSE(ed25519Verify(publicKey, message, changed)) << vector.name << " signature byte " << at;
        }
        for (size_t at : {size_t(0), size_t(16), size_t(31)}) {
            Ed25519PublicKey changed = publicKey;
            changed[at] ^= 0x01;
            EXPECT_FALSE(ed25519Verify(changed, message, signature)) << vector.name << " key byte " << at;
        }
        EXPECT_FALSE(ed25519Verify(Ed25519PublicKey{}, message, signature)) << vector.name;
        EXPECT_FALSE(ed25519Verify(publicKey, message, Ed25519Signature{})) << vector.name;
    }
    // TEST 1's signature with S + L (the group order): the same point equation, not canonical
    const Ed25519Signature malleated = arrayFromHex<64>(
        "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901554c8c7872aa064e049dbb3013fbf29380d25bf5f0595bbe24655141438e7a101b");
    EXPECT_FALSE(ed25519Verify(arrayFromHex<32>(rfc8032Vectors[0].publicKey), {}, malleated));
}

TEST(BundleCrypto, SignedByAFreshKeyVerifiesOnlyUnderIt) {
    Ed25519Seed seed{};
    Ed25519Seed other{};
    ASSERT_TRUE(randomBytes(seed));
    ASSERT_TRUE(randomBytes(other));
    ASSERT_NE(seed, other);
    const std::vector<uint8_t> manifest = randomBuffer(5000, 7);
    const Ed25519Signature signature = ed25519Sign(seed, manifest);
    EXPECT_EQ(ed25519Sign(seed, manifest), signature);
    EXPECT_TRUE(ed25519Verify(ed25519PublicKey(seed), manifest, signature));
    EXPECT_FALSE(ed25519Verify(ed25519PublicKey(other), manifest, signature));
}

TEST(BundleCrypto, KeyIdIsTheStartOfThePublicKeysSha256) {
    const Ed25519PublicKey publicKey = arrayFromHex<32>(rfc8032Vectors[0].publicKey);
    // python3 -c "import hashlib; print(hashlib.sha256(bytes.fromhex('d75a...511a')).hexdigest()[:16])"
    EXPECT_EQ(toHex(keyId(publicKey)), "21fe31dfa154a261");
    Sha256 hash;
    hash.update(publicKey.data(), publicKey.size());
    EXPECT_EQ(Sha256::toHex(hash.finish()).substr(0, 16), toHex(keyId(publicKey)));
}

TEST(BundleCrypto, XChaCha20MatchesTheDraftVectors) {
    const std::vector<uint8_t> plaintext = fromHex(xchachaPlaintext);
    ASSERT_EQ(plaintext.size(), 304u);

    std::vector<uint8_t> keystream(plaintext.size(), 0);
    draftCipher().apply(0, keystream);
    EXPECT_EQ(keystream, fromHex(xchachaKeystreamCounter0));

    std::vector<uint8_t> data = plaintext;
    draftCipher().apply(0, data);
    EXPECT_EQ(data, fromHex(xchachaCiphertextCounter0));
    draftCipher().apply(0, data);
    EXPECT_EQ(data, plaintext);

    // block counter 1 is the stream from byte 64
    data = plaintext;
    draftCipher().apply(64, data);
    EXPECT_EQ(data, fromHex(xchachaCiphertextCounter1));
}

TEST(BundleCrypto, CipherPiecesAtTheirOffsetsEqualOneCall) {
    const StreamCipher cipher = draftCipher();
    const std::vector<uint8_t> plaintext = randomBuffer(4099, 51);
    std::vector<uint8_t> whole = plaintext;
    cipher.apply(0, whole);

    std::mt19937 random(52);
    for (int round = 0; round < 200; round++) {
        std::vector<uint8_t> pieces = plaintext;
        size_t at = 0;
        while (at < pieces.size()) {
            // pieces of 0 to 200 bytes: empty ones, ones inside a block, ones across many
            const size_t take = std::min<size_t>(random() % 201, pieces.size() - at);
            cipher.apply(at, std::span<uint8_t>(pieces.data() + at, take));
            at += take;
        }
        ASSERT_EQ(pieces, whole) << "round " << round;
    }
    // any window alone, at its offset
    for (size_t start : {size_t(1), size_t(63), size_t(64), size_t(65), size_t(1000), size_t(4098)}) {
        for (size_t size : {size_t(1), size_t(2), size_t(63), size_t(64), size_t(130)}) {
            if (start + size > plaintext.size()) {
                continue;
            }
            std::vector<uint8_t> window(plaintext.begin() + start, plaintext.begin() + start + size);
            cipher.apply(start, window);
            ASSERT_TRUE(std::equal(window.begin(), window.end(), whole.begin() + start)) << start << " + " << size;
        }
    }
}

TEST(BundleCrypto, CipherCounterIs64Bits) {
    const StreamCipher cipher = draftCipher();
    // a window across block 2^32 - 1 to 2^32 (256 GiB in): one call and two pieces agree, and the
    // stream there is not the stream at block 0 again (a counter cut to 32 bits would repeat it)
    const uint64_t blockBoundary = uint64_t(1) << 32;
    const uint64_t start = blockBoundary * 64 - 10;
    std::vector<uint8_t> whole(20, 0);
    cipher.apply(start, whole);
    std::vector<uint8_t> first(10, 0);
    std::vector<uint8_t> second(10, 0);
    cipher.apply(start, first);
    cipher.apply(start + 10, second);
    EXPECT_TRUE(std::equal(first.begin(), first.end(), whole.begin()));
    EXPECT_TRUE(std::equal(second.begin(), second.end(), whole.begin() + 10));
    std::vector<uint8_t> blockZero(10, 0);
    cipher.apply(0, blockZero);
    EXPECT_NE(second, blockZero);
}

TEST(BundleCrypto, CipherKeyAndNonceEachChangeTheStream) {
    const CipherKey key = arrayFromHex<32>(xchachaKey);
    const CipherNonce nonce = arrayFromHex<24>(xchachaNonce);
    std::vector<uint8_t> base(64, 0);
    StreamCipher(key, nonce).apply(0, base);
    CipherKey otherKey = key;
    otherKey[31] ^= 1;
    // the first 16 nonce bytes go to the subkey, the last 8 to ChaCha20 itself: both count
    CipherNonce otherHead = nonce;
    otherHead[0] ^= 1;
    CipherNonce otherTail = nonce;
    otherTail[23] ^= 1;
    for (const auto& [k, n] : {std::pair{otherKey, nonce}, std::pair{key, otherHead}, std::pair{key, otherTail}}) {
        std::vector<uint8_t> stream(64, 0);
        StreamCipher(k, n).apply(0, stream);
        EXPECT_NE(stream, base);
    }
}

TEST(BundleCrypto, DerivationsAreDeterministicAndSeparated) {
    CipherKey key;
    for (size_t i = 0; i < key.size(); i++) {
        key[i] = static_cast<uint8_t>(i);
    }
    // pinned (the bundle format, R10): python3's hashlib.blake2b(bytes([kind]) +
    // len(label).to_bytes(8, 'little') + label + data, key=bytes(range(32)), digest_size=32 or 24)
    EXPECT_EQ(toHex(deriveKey(key, "pack", bytesOf("assets/a.png"))),
              "34e485e04e9f2a00706a6783a65b8c777680500d9d1cda4512b18c3396233b39");
    EXPECT_EQ(toHex(deriveNonce(key, "pack", bytesOf("assets/a.png"))), "f858253ec08ecf630771febcc66194350b9697e9dc07edfd");

    EXPECT_EQ(deriveKey(key, "pack", bytesOf("x")), deriveKey(key, "pack", bytesOf("x")));
    EXPECT_EQ(deriveNonce(key, "pack", bytesOf("x")), deriveNonce(key, "pack", bytesOf("x")));
    // label, data, key and kind each separate; the label's length keeps the split unambiguous
    const CipherKey base = deriveKey(key, "pack", bytesOf("x"));
    EXPECT_NE(deriveKey(key, "bundle", bytesOf("x")), base);
    EXPECT_NE(deriveKey(key, "pack", bytesOf("y")), base);
    EXPECT_NE(deriveKey(key, "pack", {}), base);
    EXPECT_NE(deriveKey(key, "ab", bytesOf("c")), deriveKey(key, "a", bytesOf("bc")));
    CipherKey otherKey = key;
    otherKey[0] ^= 1;
    EXPECT_NE(deriveKey(otherKey, "pack", bytesOf("x")), base);
    const CipherNonce nonce = deriveNonce(key, "pack", bytesOf("x"));
    EXPECT_FALSE(std::equal(nonce.begin(), nonce.end(), base.begin()));
}

TEST(BundleCrypto, WipeAndRandomBytes) {
    std::vector<uint8_t> secret = randomBuffer(100, 3);
    wipe(secret);
    EXPECT_TRUE(std::all_of(secret.begin(), secret.end(), [](uint8_t b) { return b == 0; }));

    // more than one getentropy call's 256 bytes: every part filled
    std::vector<uint8_t> first(1000, 0);
    std::vector<uint8_t> second(1000, 0);
    ASSERT_TRUE(randomBytes(first));
    ASSERT_TRUE(randomBytes(second));
    EXPECT_NE(first, second);
    for (size_t chunk = 0; chunk < 1000; chunk += 250) {
        EXPECT_TRUE(std::any_of(first.begin() + chunk, first.begin() + chunk + 250, [](uint8_t b) { return b != 0; })) << chunk;
    }
    EXPECT_TRUE(randomBytes({}));
}

}
