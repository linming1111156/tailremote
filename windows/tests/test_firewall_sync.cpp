#include "Firewall.h"
#include <windows.h>
#include <netfw.h>
#include <oleauto.h>
#include <wrl/client.h>
#include <atomic>
#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>

namespace {

using Microsoft::WRL::ComPtr;

int gFailures = 0;

#define CHECK(expr)                                                                 \
    do {                                                                            \
        if (!(expr)) {                                                              \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);   \
            ++gFailures;                                                            \
        }                                                                           \
    } while (0)

HRESULT copyBstr(const std::wstring& s, BSTR* out) {
    if (!out) return E_POINTER;
    *out = SysAllocStringLen(s.c_str(), static_cast<UINT>(s.size()));
    return *out ? S_OK : E_OUTOFMEMORY;
}

class FakeFwRule final : public INetFwRule {
public:
    std::wstring name;
    std::wstring appName;
    std::wstring localPorts = L"*";
    std::wstring remotePorts = L"*";
    std::wstring localAddresses = L"*";
    std::wstring remoteAddresses = L"*";
    std::wstring serviceName;
    std::wstring interfaceTypes = L"All";
    long protocol = NET_FW_IP_PROTOCOL_UDP;
    long profiles = NET_FW_PROFILE2_ALL;
    NET_FW_RULE_DIRECTION direction = NET_FW_RULE_DIR_IN;
    NET_FW_ACTION action = NET_FW_ACTION_ALLOW;
    VARIANT_BOOL enabled = VARIANT_TRUE;
    bool failQueryInterface = false;
    bool failGetName = false;
    bool failGetRemoteAddresses = false;
    bool failPutRemoteAddresses = false;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (failQueryInterface && riid == __uuidof(INetFwRule)) {
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        if (riid == IID_IUnknown || riid == IID_IDispatch || riid == __uuidof(INetFwRule)) {
            *ppv = static_cast<INetFwRule*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refCount_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = --refCount_;
        if (n == 0) delete this;
        return n;
    }

    HRESULT STDMETHODCALLTYPE GetTypeInfoCount(UINT*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetTypeInfo(UINT, LCID, ITypeInfo**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetIDsOfNames(REFIID, LPOLESTR*, UINT, LCID, DISPID*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Invoke(DISPID, REFIID, LCID, WORD, DISPPARAMS*, VARIANT*, EXCEPINFO*, UINT*) override { return E_NOTIMPL; }

    HRESULT STDMETHODCALLTYPE get_Name(BSTR* v) override {
        if (failGetName) return E_FAIL;
        return copyBstr(name, v);
    }
    HRESULT STDMETHODCALLTYPE put_Name(BSTR v) override { name = v ? v : L""; return S_OK; }
    HRESULT STDMETHODCALLTYPE get_Description(BSTR* v) override { return copyBstr(L"", v); }
    HRESULT STDMETHODCALLTYPE put_Description(BSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE get_ApplicationName(BSTR* v) override { return copyBstr(appName, v); }
    HRESULT STDMETHODCALLTYPE put_ApplicationName(BSTR v) override { appName = v ? v : L""; return S_OK; }
    HRESULT STDMETHODCALLTYPE get_ServiceName(BSTR* v) override { return copyBstr(serviceName, v); }
    HRESULT STDMETHODCALLTYPE put_ServiceName(BSTR v) override { serviceName = v ? v : L""; return S_OK; }
    HRESULT STDMETHODCALLTYPE get_Protocol(LONG* v) override { *v = protocol; return S_OK; }
    HRESULT STDMETHODCALLTYPE put_Protocol(LONG v) override { protocol = v; return S_OK; }
    HRESULT STDMETHODCALLTYPE get_LocalPorts(BSTR* v) override { return copyBstr(localPorts, v); }
    HRESULT STDMETHODCALLTYPE put_LocalPorts(BSTR v) override { localPorts = v ? v : L""; return S_OK; }
    HRESULT STDMETHODCALLTYPE get_RemotePorts(BSTR* v) override { return copyBstr(remotePorts, v); }
    HRESULT STDMETHODCALLTYPE put_RemotePorts(BSTR v) override { remotePorts = v ? v : L""; return S_OK; }
    HRESULT STDMETHODCALLTYPE get_LocalAddresses(BSTR* v) override { return copyBstr(localAddresses, v); }
    HRESULT STDMETHODCALLTYPE put_LocalAddresses(BSTR v) override { localAddresses = v ? v : L""; return S_OK; }
    HRESULT STDMETHODCALLTYPE get_RemoteAddresses(BSTR* v) override {
        if (failGetRemoteAddresses) return E_FAIL;
        return copyBstr(remoteAddresses, v);
    }
    HRESULT STDMETHODCALLTYPE put_RemoteAddresses(BSTR v) override {
        if (failPutRemoteAddresses) return E_INVALIDARG;
        if (!v || !*v || _wcsicmp(v, L"Any") == 0) return E_INVALIDARG;
        remoteAddresses = v;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_IcmpTypesAndCodes(BSTR* v) override { return copyBstr(L"", v); }
    HRESULT STDMETHODCALLTYPE put_IcmpTypesAndCodes(BSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE get_Direction(NET_FW_RULE_DIRECTION* v) override { *v = direction; return S_OK; }
    HRESULT STDMETHODCALLTYPE put_Direction(NET_FW_RULE_DIRECTION v) override { direction = v; return S_OK; }
    HRESULT STDMETHODCALLTYPE get_Interfaces(VARIANT* v) override { VariantInit(v); return S_OK; }
    HRESULT STDMETHODCALLTYPE put_Interfaces(VARIANT) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE get_InterfaceTypes(BSTR* v) override { return copyBstr(interfaceTypes, v); }
    HRESULT STDMETHODCALLTYPE put_InterfaceTypes(BSTR v) override { interfaceTypes = v ? v : L""; return S_OK; }
    HRESULT STDMETHODCALLTYPE get_Enabled(VARIANT_BOOL* v) override { *v = enabled; return S_OK; }
    HRESULT STDMETHODCALLTYPE put_Enabled(VARIANT_BOOL v) override { enabled = v; return S_OK; }
    HRESULT STDMETHODCALLTYPE get_Grouping(BSTR* v) override { return copyBstr(L"", v); }
    HRESULT STDMETHODCALLTYPE put_Grouping(BSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE get_Profiles(long* v) override { *v = profiles; return S_OK; }
    HRESULT STDMETHODCALLTYPE put_Profiles(long v) override { profiles = v; return S_OK; }
    HRESULT STDMETHODCALLTYPE get_EdgeTraversal(VARIANT_BOOL* v) override { *v = VARIANT_FALSE; return S_OK; }
    HRESULT STDMETHODCALLTYPE put_EdgeTraversal(VARIANT_BOOL) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE get_Action(NET_FW_ACTION* v) override { *v = action; return S_OK; }
    HRESULT STDMETHODCALLTYPE put_Action(NET_FW_ACTION v) override { action = v; return S_OK; }

private:
    std::atomic<ULONG> refCount_{1};
};

class FakeRuleEnum final : public IEnumVARIANT {
public:
    explicit FakeRuleEnum(std::vector<ComPtr<FakeFwRule>> items) : items_(std::move(items)) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IEnumVARIANT) {
            *ppv = static_cast<IEnumVARIANT*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refCount_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = --refCount_;
        if (n == 0) delete this;
        return n;
    }

    HRESULT STDMETHODCALLTYPE Next(ULONG celt, VARIANT* rgVar, ULONG* pCeltFetched) override {
        ULONG fetched = 0;
        while (fetched < celt && index_ < items_.size()) {
            VariantInit(&rgVar[fetched]);
            rgVar[fetched].vt = VT_DISPATCH;
            rgVar[fetched].pdispVal = items_[index_].Get();
            rgVar[fetched].pdispVal->AddRef();
            ++index_;
            ++fetched;
        }
        if (pCeltFetched) *pCeltFetched = fetched;
        return fetched == celt ? S_OK : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE Skip(ULONG celt) override { index_ += celt; return S_OK; }
    HRESULT STDMETHODCALLTYPE Reset() override { index_ = 0; return S_OK; }
    HRESULT STDMETHODCALLTYPE Clone(IEnumVARIANT**) override { return E_NOTIMPL; }

private:
    std::vector<ComPtr<FakeFwRule>> items_;
    size_t index_ = 0;
    std::atomic<ULONG> refCount_{1};
};

class FakeFwRules final : public INetFwRules {
public:
    std::vector<ComPtr<FakeFwRule>> items;
    bool failAdd = false;
    int addCount = 0;
    int removeCount = 0;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDispatch || riid == __uuidof(INetFwRules)) {
            *ppv = static_cast<INetFwRules*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refCount_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = --refCount_;
        if (n == 0) delete this;
        return n;
    }

    HRESULT STDMETHODCALLTYPE GetTypeInfoCount(UINT*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetTypeInfo(UINT, LCID, ITypeInfo**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetIDsOfNames(REFIID, LPOLESTR*, UINT, LCID, DISPID*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Invoke(DISPID, REFIID, LCID, WORD, DISPPARAMS*, VARIANT*, EXCEPINFO*, UINT*) override { return E_NOTIMPL; }

    HRESULT STDMETHODCALLTYPE get_Count(long* count) override {
        *count = static_cast<long>(items.size());
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Add(INetFwRule* rule) override {
        if (!rule) return E_INVALIDARG;
        if (failAdd) return E_ACCESSDENIED;
        ComPtr<FakeFwRule> fake(static_cast<FakeFwRule*>(rule));
        items.push_back(fake);
        ++addCount;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Remove(BSTR name) override {
        if (!name) return E_INVALIDARG;
        for (auto it = items.begin(); it != items.end(); ++it) {
            if (_wcsicmp((*it)->name.c_str(), name) == 0) {
                items.erase(it);
                ++removeCount;
                return S_OK;
            }
        }
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    }
    HRESULT STDMETHODCALLTYPE Item(BSTR name, INetFwRule** rule) override {
        if (!name || !rule) return E_INVALIDARG;
        for (const auto& item : items) {
            if (_wcsicmp(item->name.c_str(), name) == 0) {
                *rule = item.Get();
                (*rule)->AddRef();
                return S_OK;
            }
        }
        *rule = nullptr;
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    }
    HRESULT STDMETHODCALLTYPE get__NewEnum(IUnknown** newEnum) override {
        if (!newEnum) return E_POINTER;
        *newEnum = new FakeRuleEnum(items);
        return S_OK;
    }

    FakeFwRule* findOne(const wchar_t* name) const {
        for (const auto& item : items) {
            if (_wcsicmp(item->name.c_str(), name) == 0) return item.Get();
        }
        return nullptr;
    }

    int countByName(const wchar_t* name) const {
        int n = 0;
        for (const auto& item : items) {
            if (_wcsicmp(item->name.c_str(), name) == 0) ++n;
        }
        return n;
    }

private:
    std::atomic<ULONG> refCount_{1};
};

struct FactoryConfig {
    bool failPutRemoteAddresses = false;
};

long createFakeRule(void* ctx, INetFwRule** outRule) {
    if (!outRule) return E_POINTER;
    auto* rule = new FakeFwRule();
    if (ctx) {
        rule->failPutRemoteAddresses = static_cast<FactoryConfig*>(ctx)->failPutRemoteAddresses;
    }
    *outRule = rule;
    return S_OK;
}

ComPtr<FakeFwRule> makeRule(const wchar_t* name,
                            const wchar_t* app,
                            long proto,
                            const wchar_t* localPorts,
                            const wchar_t* remoteAddresses,
                            VARIANT_BOOL enabled = VARIANT_TRUE,
                            NET_FW_RULE_DIRECTION dir = NET_FW_RULE_DIR_IN,
                            NET_FW_ACTION action = NET_FW_ACTION_ALLOW) {
    ComPtr<FakeFwRule> r;
    r.Attach(new FakeFwRule());
    r->name = name;
    r->appName = app;
    r->protocol = proto;
    r->localPorts = localPorts;
    r->remoteAddresses = remoteAddresses;
    r->enabled = enabled;
    r->direction = dir;
    r->action = action;
    return r;
}

} // namespace

int main() {
    using namespace tv;
    const std::wstring kExe = L"C:\\Program Files\\TailRemote\\TailRemote.exe";
    const std::wstring kOldExe = L"C:\\Users\\Alice\\AppData\\Local\\TailRemote\\TailRemote.exe";

    // 1. RemoteAddresses syntax normalization
    {
        const auto normEmpty = normalizeFirewallRemoteAddresses(L"");
        CHECK(normEmpty.has_value() && normEmpty->empty());
        const auto normSpace = normalizeFirewallRemoteAddresses(L"   ");
        CHECK(normSpace.has_value() && normSpace->empty());
        const auto normStar = normalizeFirewallRemoteAddresses(L"*");
        CHECK(normStar.has_value() && normStar->empty());
        const auto normPaddedStar = normalizeFirewallRemoteAddresses(L" * ");
        CHECK(normPaddedStar.has_value() && normPaddedStar->empty());

        CHECK(normalizeFirewallRemoteAddresses(L"LocalSubnet") == std::optional<std::wstring>(L"LocalSubnet"));
        CHECK(normalizeFirewallRemoteAddresses(L" LocalSubnet ") == std::optional<std::wstring>(L"LocalSubnet"));
        CHECK(normalizeFirewallRemoteAddresses(L"LocalSubnet4") == std::optional<std::wstring>(L"LocalSubnet4"));
        CHECK(normalizeFirewallRemoteAddresses(L"LocalSubnet6") == std::optional<std::wstring>(L"LocalSubnet6"));
        CHECK(normalizeFirewallRemoteAddresses(L"Intranet") == std::optional<std::wstring>(L"Intranet"));
        CHECK(normalizeFirewallRemoteAddresses(L"CaptivePortal") == std::optional<std::wstring>(L"CaptivePortal"));
        CHECK(normalizeFirewallRemoteAddresses(L"DNS4,Internet6") == std::optional<std::wstring>(L"DNS4,Internet6"));
        CHECK(normalizeFirewallRemoteAddresses(L"192.168.1.0/255.255.255.0") ==
              std::optional<std::wstring>(L"192.168.1.0/255.255.255.0"));
        CHECK(normalizeFirewallRemoteAddresses(L"100.64.0.0/10, 192.168.1.0/24") ==
              std::optional<std::wstring>(L"100.64.0.0/10,192.168.1.0/24"));
        CHECK(normalizeFirewallRemoteAddresses(L"192.168.1.1-192.168.1.50,fd7a:115c:a1e0::/48") ==
              std::optional<std::wstring>(L"192.168.1.1-192.168.1.50,fd7a:115c:a1e0::/48"));
        CHECK(normalizeFirewallRemoteAddresses(L"fd7a::1-fd7a::ff") ==
              std::optional<std::wstring>(L"fd7a::1-fd7a::ff"));
        CHECK(normalizeFirewallRemoteAddresses(L"LocalSubnet,localsubnet") ==
              std::optional<std::wstring>(L"LocalSubnet"));

        // Reject invalid syntax, keywords, wildcards in lists, bad masks/prefixes/ranges
        CHECK(!normalizeFirewallRemoteAddresses(L"Any").has_value());
        CHECK(!normalizeFirewallRemoteAddresses(L"any").has_value());
        CHECK(!normalizeFirewallRemoteAddresses(L"not_an_address").has_value());
        CHECK(!normalizeFirewallRemoteAddresses(L"999.1.2.3").has_value());
        CHECK(!normalizeFirewallRemoteAddresses(L"192.168.1.0/99").has_value());
        CHECK(!normalizeFirewallRemoteAddresses(L"192.168.1.0/255.0.255.0").has_value());
        CHECK(!normalizeFirewallRemoteAddresses(L"fd7a::/129").has_value());
        CHECK(!normalizeFirewallRemoteAddresses(L"192.168.1.50-192.168.1.10").has_value());
        CHECK(!normalizeFirewallRemoteAddresses(L"fd7a::ff-fd7a::1").has_value());
        CHECK(!normalizeFirewallRemoteAddresses(L"*,LocalSubnet").has_value());
        CHECK(!normalizeFirewallRemoteAddresses(L"LocalSubnet,*").has_value());
        CHECK(!normalizeFirewallRemoteAddresses(L"*,*").has_value());
        CHECK(!normalizeFirewallRemoteAddresses(L",").has_value());
        CHECK(!normalizeFirewallRemoteAddresses(L"LocalSubnet,").has_value());
        CHECK(!normalizeFirewallRemoteAddresses(L",LocalSubnet").has_value());
        CHECK(!normalizeFirewallRemoteAddresses(L"Local Subnet").has_value());
        CHECK(!normalizeFirewallRemoteAddresses(L"LocalSubnet\x01").has_value());
    }

    // 2. Priority tier selection
    {
        CHECK(selectPreservedFirewallRemoteAddresses({}).empty());
        CHECK(selectPreservedFirewallRemoteAddresses({{true, true, L"LocalSubnet"}}) == L"LocalSubnet");
        CHECK(selectPreservedFirewallRemoteAddresses({{false, true, L"LocalSubnet"}}) == L"LocalSubnet");
        CHECK(selectPreservedFirewallRemoteAddresses({{true, false, L"LocalSubnet"}}) == L"LocalSubnet");
        CHECK(selectPreservedFirewallRemoteAddresses({{false, false, L"LocalSubnet"}}) == L"LocalSubnet");
        CHECK(selectPreservedFirewallRemoteAddresses(
                  {{true, true, L"*"}, {true, true, L"LocalSubnet"}}) == L"LocalSubnet");
        CHECK(selectPreservedFirewallRemoteAddresses(
                  {{true, true, L"LocalSubnet"}, {true, true, L"*"}}) == L"LocalSubnet");
        CHECK(selectPreservedFirewallRemoteAddresses(
                  {{true, true, L"LocalSubnet"}, {true, true, L"100.64.0.0/10,localsubnet"}}) ==
              L"LocalSubnet,100.64.0.0/10");
        // Tier 0 > Tier 1 > Tier 2 > Tier 3
        CHECK(selectPreservedFirewallRemoteAddresses(
                  {{true, true, L"*"}, {false, true, L"LocalSubnet"}}).empty());
        CHECK(selectPreservedFirewallRemoteAddresses(
                  {{false, true, L"LocalSubnet4"}, {true, false, L"LocalSubnet6"}}) == L"LocalSubnet4");
        CHECK(selectPreservedFirewallRemoteAddresses(
                  {{true, false, L"LocalSubnet4"}, {false, false, L"LocalSubnet6"}}) == L"LocalSubnet4");
        CHECK(selectPreservedFirewallRemoteAddresses(
                  {{true, true, L"bad token"}, {false, true, L"LocalSubnet"}}) == L"LocalSubnet");
    }

    // 3. Production COM sync: fresh install defaults to *
    {
        ComPtr<FakeFwRules> rules;
        rules.Attach(new FakeFwRules());
        CHECK(syncFirewallRules(rules.Get(), kExe, L"7444", createFakeRule, nullptr));
        CHECK(rules->countByName(L"TailRemote (UDP)") == 1);
        CHECK(rules->countByName(L"TailRemote (TCP)") == 1);
        CHECK(rules->findOne(L"TailRemote (UDP)")->remoteAddresses == L"*");
        CHECK(rules->findOne(L"TailRemote (TCP)")->remoteAddresses == L"*");
        CHECK(rules->findOne(L"TailRemote (TCP)")->localPorts == L"7444");
    }

    // 4. Production COM sync: in-place no-op fast path preserves custom RemoteAddresses without mutation
    {
        ComPtr<FakeFwRules> rules;
        rules.Attach(new FakeFwRules());
        rules->items.push_back(makeRule(L"TailRemote (UDP)", kExe.c_str(), NET_FW_IP_PROTOCOL_UDP, L"*", L"LocalSubnet"));
        rules->items.push_back(makeRule(L"TailRemote (TCP)", kExe.c_str(), NET_FW_IP_PROTOCOL_TCP, L"7444", L"100.64.0.0/10,LocalSubnet"));
        CHECK(syncFirewallRules(rules.Get(), kExe, L"7444", createFakeRule, nullptr));
        CHECK(rules->removeCount == 0);
        CHECK(rules->addCount == 0);
        CHECK(rules->findOne(L"TailRemote (UDP)")->remoteAddresses == L"LocalSubnet");
        CHECK(rules->findOne(L"TailRemote (TCP)")->remoteAddresses == L"100.64.0.0/10,LocalSubnet");
    }

    // 5. Production COM sync: Direct Network port change preserves TCP scope; UDP untouched
    {
        ComPtr<FakeFwRules> rules;
        rules.Attach(new FakeFwRules());
        rules->items.push_back(makeRule(L"TailRemote (UDP)", kExe.c_str(), NET_FW_IP_PROTOCOL_UDP, L"*", L"LocalSubnet"));
        rules->items.push_back(makeRule(L"TailRemote (TCP)", kExe.c_str(), NET_FW_IP_PROTOCOL_TCP, L"7444", L"192.168.1.0/255.255.255.0"));
        CHECK(syncFirewallRules(rules.Get(), kExe, L"8444", createFakeRule, nullptr));
        CHECK(rules->removeCount == 1);
        CHECK(rules->addCount == 1);
        CHECK(rules->findOne(L"TailRemote (UDP)")->remoteAddresses == L"LocalSubnet");
        CHECK(rules->findOne(L"TailRemote (TCP)")->localPorts == L"8444");
        CHECK(rules->findOne(L"TailRemote (TCP)")->remoteAddresses == L"192.168.1.0/255.255.255.0");
    }

    // 6. Production COM sync: failed get_RemoteAddresses fails closed without deleting or widening
    {
        ComPtr<FakeFwRules> rules;
        rules.Attach(new FakeFwRules());
        rules->items.push_back(makeRule(L"TailRemote (UDP)", kExe.c_str(), NET_FW_IP_PROTOCOL_UDP, L"*", L"LocalSubnet"));
        auto tcpRule = makeRule(L"TailRemote (TCP)", kExe.c_str(), NET_FW_IP_PROTOCOL_TCP, L"7444", L"LocalSubnet");
        tcpRule->failGetRemoteAddresses = true;
        rules->items.push_back(tcpRule);
        CHECK(!syncFirewallRules(rules.Get(), kExe, L"8444", createFakeRule, nullptr));
        CHECK(rules->removeCount == 0);
        CHECK(rules->addCount == 0);
        CHECK(rules->findOne(L"TailRemote (TCP)")->remoteAddresses == L"LocalSubnet");
    }

    // 7. Production COM sync: failed put_RemoteAddresses fails closed before deletion
    {
        ComPtr<FakeFwRules> rules;
        rules.Attach(new FakeFwRules());
        rules->items.push_back(makeRule(L"TailRemote (UDP)", kExe.c_str(), NET_FW_IP_PROTOCOL_UDP, L"*", L"LocalSubnet"));
        rules->items.push_back(makeRule(L"TailRemote (TCP)", kExe.c_str(), NET_FW_IP_PROTOCOL_TCP, L"7444", L"LocalSubnet"));
        FactoryConfig cfg{true};
        CHECK(!syncFirewallRules(rules.Get(), kExe, L"8444", createFakeRule, &cfg));
        CHECK(rules->removeCount == 0);
        CHECK(rules->addCount == 0);
        CHECK(rules->findOne(L"TailRemote (TCP)")->localPorts == L"7444");
        CHECK(rules->findOne(L"TailRemote (TCP)")->remoteAddresses == L"LocalSubnet");
    }

    // 8. Production COM sync: eligibility gate ignores BLOCK, outbound, and mismatched protocol; no UDP->TCP cross-pollination
    {
        ComPtr<FakeFwRules> rules;
        rules.Attach(new FakeFwRules());
        rules->items.push_back(makeRule(L"TailRemote (UDP)", kExe.c_str(), NET_FW_IP_PROTOCOL_UDP, L"*", L"1.2.3.4",
                                        VARIANT_TRUE, NET_FW_RULE_DIR_IN, NET_FW_ACTION_BLOCK));
        rules->items.push_back(makeRule(L"TailRemote (UDP)", kExe.c_str(), NET_FW_IP_PROTOCOL_UDP, L"*", L"5.6.7.8",
                                        VARIANT_TRUE, NET_FW_RULE_DIR_OUT, NET_FW_ACTION_ALLOW));
        rules->items.push_back(makeRule(L"TailRemote (UDP)", kExe.c_str(), NET_FW_IP_PROTOCOL_TCP, L"*", L"9.9.9.9",
                                        VARIANT_TRUE, NET_FW_RULE_DIR_IN, NET_FW_ACTION_ALLOW));
        CHECK(syncFirewallRules(rules.Get(), kExe, L"7444", createFakeRule, nullptr));
        CHECK(rules->findOne(L"TailRemote (UDP)")->remoteAddresses == L"*");
        CHECK(rules->findOne(L"TailRemote (TCP)")->remoteAddresses == L"*");

        // UDP custom scope must not cross-pollinate to newly created TCP rule
        rules->items.clear();
        rules->items.push_back(makeRule(L"TailRemote (UDP)", kExe.c_str(), NET_FW_IP_PROTOCOL_UDP, L"*", L"100.64.0.0/10"));
        CHECK(syncFirewallRules(rules.Get(), kExe, L"7444", createFakeRule, nullptr));
        CHECK(rules->findOne(L"TailRemote (UDP)")->remoteAddresses == L"100.64.0.0/10");
        CHECK(rules->findOne(L"TailRemote (TCP)")->remoteAddresses == L"*");
    }

    // 9. Production COM sync: path move + multi-tier duplicates + disabling Direct Network
    {
        ComPtr<FakeFwRules> rules;
        rules.Attach(new FakeFwRules());
        rules->items.push_back(makeRule(L"TailRemote (UDP)", kOldExe.c_str(), NET_FW_IP_PROTOCOL_UDP, L"*", L"LocalSubnet4", VARIANT_TRUE));
        rules->items.push_back(makeRule(L"TailRemote (UDP)", kOldExe.c_str(), NET_FW_IP_PROTOCOL_UDP, L"*", L"100.64.0.0/10", VARIANT_FALSE));
        rules->items.push_back(makeRule(L"TailRemote (TCP)", kExe.c_str(), NET_FW_IP_PROTOCOL_TCP, L"7444", L"LocalSubnet", VARIANT_TRUE));
        CHECK(syncFirewallRules(rules.Get(), kExe, L"", createFakeRule, nullptr));
        CHECK(rules->countByName(L"TailRemote (UDP)") == 1);
        CHECK(rules->findOne(L"TailRemote (UDP)")->appName == kExe);
        CHECK(rules->findOne(L"TailRemote (UDP)")->remoteAddresses == L"LocalSubnet4");
        CHECK(rules->countByName(L"TailRemote (TCP)") == 0);
    }

    // 10. Production COM sync: failed QueryInterface or get_Name fails closed with zero mutations
    {
        ComPtr<FakeFwRules> rules;
        rules.Attach(new FakeFwRules());
        auto tcpRule = makeRule(L"TailRemote (TCP)", kExe.c_str(), NET_FW_IP_PROTOCOL_TCP, L"7444", L"LocalSubnet");
        tcpRule->failGetName = true;
        rules->items.push_back(tcpRule);
        CHECK(!syncFirewallRules(rules.Get(), kExe, L"8444", createFakeRule, nullptr));
        CHECK(rules->removeCount == 0);
        CHECK(rules->addCount == 0);

        tcpRule->failGetName = false;
        tcpRule->failQueryInterface = true;
        CHECK(!syncFirewallRules(rules.Get(), kExe, L"8444", createFakeRule, nullptr));
        CHECK(rules->removeCount == 0);
        CHECK(rules->addCount == 0);
    }

    // 11. Production COM sync: preserves CaptivePortal, DNS4, and Internet6 keywords
    {
        ComPtr<FakeFwRules> rules;
        rules.Attach(new FakeFwRules());
        rules->items.push_back(makeRule(L"TailRemote (UDP)", kExe.c_str(), NET_FW_IP_PROTOCOL_UDP, L"*", L"CaptivePortal,DNS4"));
        rules->items.push_back(makeRule(L"TailRemote (TCP)", kExe.c_str(), NET_FW_IP_PROTOCOL_TCP, L"7444", L"Internet6"));
        CHECK(syncFirewallRules(rules.Get(), kExe, L"7444", createFakeRule, nullptr));
        CHECK(rules->removeCount == 0);
        CHECK(rules->addCount == 0);
        CHECK(syncFirewallRules(rules.Get(), kExe, L"8444", createFakeRule, nullptr));
        CHECK(rules->findOne(L"TailRemote (UDP)")->remoteAddresses == L"CaptivePortal,DNS4");
        CHECK(rules->findOne(L"TailRemote (TCP)")->localPorts == L"8444");
        CHECK(rules->findOne(L"TailRemote (TCP)")->remoteAddresses == L"Internet6");
    }

    // 12. Failed TCP replacement and subsequent sync preserve the original scope
    {
        ComPtr<FakeFwRules> rules;
        rules.Attach(new FakeFwRules());
        rules->items.push_back(makeRule(L"TailRemote (UDP)", kExe.c_str(), NET_FW_IP_PROTOCOL_UDP, L"*", L"*"));
        auto tcp = makeRule(L"TailRemote (TCP)", kExe.c_str(), NET_FW_IP_PROTOCOL_TCP, L"7444", L"LocalSubnet");
        rules->items.push_back(tcp);
        rules->failAdd = true;
        CHECK(!syncFirewallRules(rules.Get(), kExe, L"8444", createFakeRule, nullptr));
        CHECK(rules->findOne(L"TailRemote (TCP)") == tcp.Get());
        CHECK(tcp->localPorts == L"7444");
        CHECK(tcp->remoteAddresses == L"LocalSubnet");

        rules->failAdd = false;
        CHECK(syncFirewallRules(rules.Get(), kExe, L"8444", createFakeRule, nullptr));
        CHECK(rules->items.size() == 2);
        auto* updated = rules->findOne(L"TailRemote (TCP)");
        CHECK(updated && updated->localPorts == L"8444");
        CHECK(updated && updated->remoteAddresses == L"LocalSubnet");
    }

    if (gFailures > 0) {
        std::fprintf(stderr, "test_firewall_sync: %d failure(s)\n", gFailures);
        return 1;
    }
    std::printf("test_firewall_sync: PASS\n");
    return 0;
}
