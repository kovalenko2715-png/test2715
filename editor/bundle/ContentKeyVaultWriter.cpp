// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "bundle/ContentKeyVaultWriter.h"

#include "bundle/BundleContentCipher.h"

#include <cstdio>
#include <cstring>
#include <utility>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    // what the entries of a build are: (key, certificate) pairs, the current key first
    struct WriterEntry {
        const BundleContentKey* key = nullptr;
        bundle::CertificateDigest certificate{};
    };

    std::vector<WriterEntry> writerEntries(const std::vector<BundleContentKey>& keys, const std::vector<bundle::CertificateDigest>& certificates) {
        std::vector<WriterEntry> entries;
        const std::vector<bundle::CertificateDigest> unbound(1, bundle::CertificateDigest{});
        for (const BundleContentKey& key : keys)
            for (const bundle::CertificateDigest& certificate : certificates.empty() ? unbound : certificates) entries.push_back({&key, certificate});
        return entries;
    }

    void writerXor(uint8_t* into, const uint8_t* from, size_t size) {
        for (size_t i = 0; i < size; i++) into[i] = static_cast<uint8_t>(into[i] ^ from[i]);
    }

    void writerPutLe32(std::vector<uint8_t>& out, uint32_t value) {
        for (int i = 0; i < 4; i++) out.push_back(static_cast<uint8_t>(value >> (8 * i)));
    }

    // key ^ mask: what the three shares of an entry XOR to
    bundle::CipherKey writerCombined(const bundle::VaultContext& context, const WriterEntry& entry) {
        bundle::CipherKey combined = entry.key->key;
        bundle::CipherKey mask = bundle::vaultMask(context, entry.certificate);
        writerXor(combined.data(), mask.data(), mask.size());
        bundle::wipe(mask);
        return combined;
    }

    // a deterministic byte source: XChaCha20's key stream under a seed derived from the current key
    class WriterRandom {
    public:
        explicit WriterRandom(const bundle::CipherKey& seed): cipher(seed, bundle::CipherNonce{}) {}

        uint8_t next() {
            if (used == block.size()) {
                block.fill(0);
                cipher.apply(offset, block);
                offset += block.size();
                used = 0;
            }
            return block[used++];
        }
        // a value in [0, bound)
        uint8_t below(unsigned bound) { return static_cast<uint8_t>(next() % bound); }

        ~WriterRandom() { bundle::wipe(block); }
        WriterRandom(const WriterRandom&) = delete;
        WriterRandom& operator=(const WriterRandom&) = delete;

    private:
        bundle::StreamCipher cipher;
        std::array<uint8_t, 64> block{};
        size_t used = 64;
        uint64_t offset = 0;
    };

    void writerApply(std::array<uint8_t, 32>& s, const vaultwriter::RoutineOp& op) {
        using Kind = vaultwriter::RoutineOp::Kind;
        uint8_t& t = s[op.target];
        switch (op.kind) {
            case Kind::XorValue: t = static_cast<uint8_t>(t ^ op.value); break;
            case Kind::AddValue: t = static_cast<uint8_t>(t + op.value); break;
            case Kind::Rotate: t = static_cast<uint8_t>((t << op.value) | (t >> (8 - op.value))); break;
            case Kind::XorFrom: t = static_cast<uint8_t>(t ^ s[op.source]); break;
            case Kind::AddFrom: t = static_cast<uint8_t>(t + s[op.source]); break;
            case Kind::SubFrom: t = static_cast<uint8_t>(t - s[op.source]); break;
        }
    }

    // a program ending at `target`: a random start, random operations, then the XOR that lands it
    vaultwriter::RoutineShare writerProgram(WriterRandom& random, const std::array<uint8_t, 32>& target) {
        using Kind = vaultwriter::RoutineOp::Kind;
        vaultwriter::RoutineShare share;
        for (uint8_t& value : share.start) value = random.next();
        std::array<uint8_t, 32> state = share.start;
        const size_t count = 48 + random.below(32);
        for (size_t i = 0; i < count; i++) {
            vaultwriter::RoutineOp op;
            op.kind = static_cast<Kind>(random.below(6));
            op.target = random.below(32);
            op.source = static_cast<uint8_t>((op.target + 1 + random.below(31)) % 32);
            op.value = op.kind == Kind::Rotate ? static_cast<uint8_t>(1 + random.below(7)) : random.next();
            share.ops.push_back(op);
            writerApply(state, op);
        }
        // the landing XORs, in a random order, so no 32 constants in a row spell anything
        std::array<uint8_t, 32> order;
        for (size_t i = 0; i < order.size(); i++) order[i] = static_cast<uint8_t>(i);
        for (size_t i = order.size() - 1; i > 0; i--) std::swap(order[i], order[random.below(static_cast<unsigned>(i + 1))]);
        for (const uint8_t at : order) share.ops.push_back({Kind::XorValue, at, at, static_cast<uint8_t>(state[at] ^ target[at])});
        bundle::wipe(state);
        return share;
    }

    std::string writerHex(uint8_t value) {
        char text[8];
        std::snprintf(text, sizeof(text), "0x%02xu", static_cast<unsigned>(value));
        return text;
    }

}

std::vector<uint8_t> vaultwriter::encodeKeyBlock(const bundle::VaultContext& context, const std::vector<BundleContentKey>& keys,
                                                 const std::vector<bundle::CertificateDigest>& certificates) {
    const std::vector<WriterEntry> entries = writerEntries(keys, certificates);
    std::vector<uint8_t> block(bundle::KeyBlockLayout::MAGIC, bundle::KeyBlockLayout::MAGIC + sizeof(bundle::KeyBlockLayout::MAGIC));
    block.push_back(bundle::KeyBlockLayout::VERSION);
    block.push_back(certificates.empty() ? 0 : bundle::KeyBlockLayout::FLAG_BOUND);
    block.push_back(static_cast<uint8_t>(entries.size() & 0xff));
    block.push_back(static_cast<uint8_t>(entries.size() >> 8));
    const std::vector<uint8_t> contextBytes = bundle::vaultContextBytes(context);
    for (size_t e = 0; e < entries.size(); e++) {
        const bundle::PackKeyId id = bundle::ownKeyId(entries[e].key->key);
        block.insert(block.end(), id.begin(), id.end());
        std::array<bundle::CipherKey, 3> shares;
        // S1 and S2 derived from the key and where they go, S3 what makes the three the key
        for (uint32_t i = 0; i < 2; i++) {
            std::vector<uint8_t> data = contextBytes;
            writerPutLe32(data, static_cast<uint32_t>(e));
            shares[i] = bundle::deriveKey(entries[e].key->key, i == 0 ? "jasperengine.vault.split.1" : "jasperengine.vault.split.2", data);
        }
        shares[2] = writerCombined(context, entries[e]);
        writerXor(shares[2].data(), shares[0].data(), 32);
        writerXor(shares[2].data(), shares[1].data(), 32);
        for (uint32_t i = 0; i < 3; i++) {
            bundle::CipherKey stored = bundle::vaultShareStream(context, static_cast<uint32_t>(e), i);
            writerXor(stored.data(), shares[i].data(), 32);
            block.insert(block.end(), stored.begin(), stored.end());
            bundle::wipe(stored);
            bundle::wipe(shares[i]);
        }
    }
    return block;
}

vaultwriter::KeyRoutine vaultwriter::generateKeyRoutine(const bundle::VaultContext& context, const std::vector<BundleContentKey>& keys,
                                                        const std::vector<bundle::CertificateDigest>& certificates) {
    KeyRoutine routine;
    routine.bound = !certificates.empty();
    if (keys.empty()) return routine;
    bundle::CipherKey seed = bundle::deriveKey(keys.front().key, "jasperengine.vault.routine", bundle::vaultContextBytes(context));
    WriterRandom random(seed);
    bundle::wipe(seed);
    for (const WriterEntry& entry : writerEntries(keys, certificates)) {
        RoutineEntry out;
        out.keyId = bundle::ownKeyId(entry.key->key);
        std::array<std::array<uint8_t, 32>, 3> shares;
        for (uint8_t& value : shares[0]) value = random.next();
        for (uint8_t& value : shares[1]) value = random.next();
        bundle::CipherKey combined = writerCombined(context, entry);
        for (size_t j = 0; j < 32; j++) shares[2][j] = static_cast<uint8_t>(combined[j] ^ shares[0][j] ^ shares[1][j]);
        bundle::wipe(combined);
        for (size_t i = 0; i < 3; i++) {
            out.shares[i] = writerProgram(random, shares[i]);
            bundle::wipe(shares[i]);
        }
        routine.entries.push_back(std::move(out));
    }
    return routine;
}

std::array<uint8_t, 32> vaultwriter::runShare(const RoutineShare& share) {
    std::array<uint8_t, 32> state = share.start;
    for (const RoutineOp& op : share.ops) writerApply(state, op);
    return state;
}

std::array<uint8_t, 32> vaultwriter::runEntry(const RoutineEntry& entry) {
    std::array<uint8_t, 32> out{};
    for (const RoutineShare& share : entry.shares) {
        std::array<uint8_t, 32> value = runShare(share);
        writerXor(out.data(), value.data(), 32);
        bundle::wipe(value);
    }
    return out;
}

std::string vaultwriter::keyRoutineSource(const KeyRoutine& routine) {
    std::string out;
    out += "// content_keys.cpp: generated by JasperEngine Editor for this build alone (Protect Content,\n";
    out += "// docs/specs/content-bundles.md R59). Do not edit: every Compile build writes its own.\n\n";
    out += "#include \"bundle/ContentKeyRoutine.h\"\n\n#include <array>\n#include <cstdint>\n\nnamespace {\n\n";
    for (size_t e = 0; e < routine.entries.size(); e++) {
        const RoutineEntry& entry = routine.entries[e];
        out += "void jasperContentKeyEntry" + std::to_string(e) + "(uint8_t* out) {\n";
        // volatile: the compiler must run the operations, not fold them into their result
        for (size_t i = 0; i < entry.shares.size(); i++) out += "    volatile uint8_t s" + std::to_string(i) + "[32];\n";
        for (size_t i = 0; i < entry.shares.size(); i++) {
            const RoutineShare& share = entry.shares[i];
            const std::string name = "s" + std::to_string(i);
            for (size_t j = 0; j < share.start.size(); j++) out += "    " + name + "[" + std::to_string(j) + "] = " + writerHex(share.start[j]) + ";\n";
            for (const RoutineOp& op : share.ops) {
                const std::string t = name + "[" + std::to_string(op.target) + "]";
                const std::string from = name + "[" + std::to_string(op.source) + "]";
                std::string value;
                switch (op.kind) {
                    case RoutineOp::Kind::XorValue: value = t + " ^ " + writerHex(op.value); break;
                    case RoutineOp::Kind::AddValue: value = t + " + " + writerHex(op.value); break;
                    case RoutineOp::Kind::Rotate:
                        value = "(" + t + " << " + std::to_string(op.value) + ") | (" + t + " >> " + std::to_string(8 - op.value) + ")";
                        break;
                    case RoutineOp::Kind::XorFrom: value = t + " ^ " + from; break;
                    case RoutineOp::Kind::AddFrom: value = t + " + " + from; break;
                    case RoutineOp::Kind::SubFrom: value = t + " - " + from; break;
                }
                out += "    " + t + " = static_cast<uint8_t>(" + value + ");\n";
            }
        }
        out += "    for (int i = 0; i < 32; i++) out[i] = static_cast<uint8_t>(s0[i] ^ s1[i] ^ s2[i]);\n";
        out += "    for (int i = 0; i < 32; i++) {\n        s0[i] = 0;\n        s1[i] = 0;\n        s2[i] = 0;\n    }\n}\n\n";
    }
    out += "void jasperContentKeyRoutine(uint32_t entry, uint8_t* out) {\n    switch (entry) {\n";
    for (size_t e = 0; e < routine.entries.size(); e++)
        out += "        case " + std::to_string(e) + ": jasperContentKeyEntry" + std::to_string(e) + "(out); return;\n";
    out += "        default: break;\n    }\n    for (int i = 0; i < 32; i++) out[i] = 0;\n}\n\n";
    out += "const std::array<uint8_t, 16> jasperContentKeyIds[" + std::to_string(routine.entries.size()) + "] = {\n";
    for (const RoutineEntry& entry : routine.entries) {
        out += "    {{";
        for (size_t j = 0; j < entry.keyId.size(); j++) out += (j ? ", " : "") + writerHex(entry.keyId[j]);
        out += "}},\n";
    }
    out += "};\n\n";
    out += "struct JasperContentKeyRegistrar {\n    JasperContentKeyRegistrar() {\n";
    out += "        jasperengine::bundle::setCompiledKeyRoutine(&jasperContentKeyRoutine, jasperContentKeyIds, " + std::to_string(routine.entries.size()) +
           ", " + (routine.bound ? "true" : "false") + ");\n    }\n} jasperContentKeyRegistrar;\n\n}\n";
    return out;
}
