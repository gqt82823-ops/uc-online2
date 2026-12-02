#include <cstdio>
#include <cstdint>
#include <cstring>

namespace {
constexpr uint32_t kSpacewarAppId = 480U;
constexpr uint32_t kDubNightLiveAppId = 5099290U;
constexpr uint64_t kDummyQueryHandle = 1ULL;
constexpr uint64_t kDummyApiCall = 1ULL;

using FnCreateQueryAllUGC_t = uint64_t(__fastcall*)(void* self, int queryType, int matchingUGCType, int sortOrder, uint32_t creatorAppID, uint32_t consumerAppID, uint32_t page);
using FnCreateQueryDetails_t = uint64_t(__fastcall*)(void* self, const uint64_t* pvecPublishedFileID, uint32_t numPublishedFileIDs);
using FnSendQueryUGC_t = uint64_t(__fastcall*)(void* self, uint64_t handle);
using FnReleaseQueryUGC_t = bool(__fastcall*)(void* self, uint64_t handle);

FnCreateQueryAllUGC_t g_OrigCreateQueryAll = nullptr;
FnCreateQueryDetails_t g_OrigCreateQueryDetails = nullptr;
FnSendQueryUGC_t g_OrigSendQuery = nullptr;
FnReleaseQueryUGC_t g_OrigReleaseQuery = nullptr;
void* g_HookedUgcInstance = nullptr;
bool g_BaseAppIdSet = false;

void SetAppIdEnv(uint32_t appId)
{
	char buf[16] = {};
	std::snprintf(buf, sizeof(buf), "%u", static_cast<unsigned>(appId));
	SetEnvironmentVariableA("SteamAppId", buf);
	SetEnvironmentVariableA("SteamGameId", buf);
}

void EnsureSpacewarBaseAppId()
{
	if (g_BaseAppIdSet) {
		return;
	}
	SetAppIdEnv(kSpacewarAppId);
	g_BaseAppIdSet = true;
	UCOLOG("[UCOnline2] Base SteamAppId/SteamGameId set to Spacewar (480)\r\n");
}

struct ScopedWorkshopOnlyAppId {
	bool active = false;

	ScopedWorkshopOnlyAppId() {
		EnsureSpacewarBaseAppId();
		SetAppIdEnv(kDubNightLiveAppId);
		active = true;
	}

	~ScopedWorkshopOnlyAppId() {
		if (active) {
			SetAppIdEnv(kSpacewarAppId);
		}
	}
};

uint64_t __fastcall Hooked_CreateQueryAllUGCRequest(
	void* self, int queryType, int matchingUGCType, int sortOrder,
	uint32_t creatorAppID, uint32_t consumerAppID, uint32_t page)
{
	ScopedWorkshopOnlyAppId workshopGuard;
	uint32_t creatorApp = creatorAppID ? creatorAppID : kDubNightLiveAppId;
	uint32_t consumerApp = consumerAppID ? consumerAppID : kDubNightLiveAppId;
	uint64_t res = g_OrigCreateQueryAll
		? g_OrigCreateQueryAll(self, queryType, matchingUGCType, sortOrder, creatorApp, consumerApp, page)
		: 0ULL;
	if (res == 0ULL || res == ~0ULL) {
		UCOLOG("[UCOnline2] Spoofed CreateQueryAllUGCRequest -> handle=1 (WorkshopAppId=%u)\r\n", kDubNightLiveAppId);
		return kDummyQueryHandle;
	}
	return res;
}

uint64_t __fastcall Hooked_CreateQueryUGCDetailsRequest(
	void* self, const uint64_t* pvecPublishedFileID, uint32_t numPublishedFileIDs)
{
	ScopedWorkshopOnlyAppId workshopGuard;
	uint64_t res = g_OrigCreateQueryDetails
		? g_OrigCreateQueryDetails(self, pvecPublishedFileID, numPublishedFileIDs)
		: 0ULL;
	if (res == 0ULL || res == ~0ULL) {
		UCOLOG("[UCOnline2] Spoofed CreateQueryUGCDetailsRequest -> handle=1\r\n");
		return kDummyQueryHandle;
	}
	return res;
}

uint64_t __fastcall Hooked_SendQueryUGCRequest(void* self, uint64_t handle)
{
	ScopedWorkshopOnlyAppId workshopGuard;
	if (handle == kDummyQueryHandle) {
		UCOLOG("[UCOnline2] Spoofed SendQueryUGCRequest for dummy handle -> call=1\r\n");
		return kDummyApiCall;
	}
	uint64_t res = g_OrigSendQuery ? g_OrigSendQuery(self, handle) : 0ULL;
	if (res == 0ULL || res == ~0ULL) {
		UCOLOG("[UCOnline2] Spoofed SendQueryUGCRequest fallback -> call=1\r\n");
		return kDummyApiCall;
	}
	return res;
}

bool __fastcall Hooked_ReleaseQueryUGCRequest(void* self, uint64_t handle)
{
	if (handle == kDummyQueryHandle) {
		return true;
	}
	return g_OrigReleaseQuery ? g_OrigReleaseQuery(self, handle) : true;
}

void HookUgcVtableOnce(ISteamUGC* ugc)
{
	EnsureSpacewarBaseAppId();

	if (!ugc || g_HookedUgcInstance == static_cast<void*>(ugc)) {
		return;
	}

	void** vtable = *reinterpret_cast<void***>(ugc);
	if (!vtable) {
		return;
	}

	auto swapSlot = [&](size_t idx, void* hookFn, void** origOut) {
		DWORD oldProtect = 0;
		if (VirtualProtect(&vtable[idx], sizeof(void*), PAGE_EXECUTE_READWRITE, &oldProtect)) {
			if (!*origOut) {
				*origOut = vtable[idx];
			}
			vtable[idx] = hookFn;
			VirtualProtect(&vtable[idx], sizeof(void*), oldProtect, &oldProtect);
		}
	};

	swapSlot(1, reinterpret_cast<void*>(&Hooked_CreateQueryAllUGCRequest), reinterpret_cast<void**>(&g_OrigCreateQueryAll));
	swapSlot(2, reinterpret_cast<void*>(&Hooked_CreateQueryUGCDetailsRequest), reinterpret_cast<void**>(&g_OrigCreateQueryDetails));
	swapSlot(3, reinterpret_cast<void*>(&Hooked_SendQueryUGCRequest), reinterpret_cast<void**>(&g_OrigSendQuery));
	swapSlot(12, reinterpret_cast<void*>(&Hooked_ReleaseQueryUGCRequest), reinterpret_cast<void**>(&g_OrigReleaseQuery));

	g_HookedUgcInstance = static_cast<void*>(ugc);
	UCOLOG("[UCOnline2] Hooked ISteamUGC vtable on %p (Base=480, Workshop=5099290)\r\n", g_HookedUgcInstance);
}
} // namespace

S_API ISteamApps* S_CALLTYPE SteamApps()
{
	EnsureSpacewarBaseAppId();
	return g_bClientReady ? &s_AppsStub : nullptr;
}

S_API ISteamClient* S_CALLTYPE SteamClient()
{
	EnsureSpacewarBaseAppId();
	UCOLOG("[UCOnline2] SteamClient\r\n");
	return g_pSteamClientLegacy ? g_pSteamClientLegacy : g_pSteamClientSafe;
}

S_API ISteamController* S_CALLTYPE SteamController()
{
	EnsureSpacewarBaseAppId();
	UCOLOG("[UCOnline2] SteamController\r\n");
	return g_bClientReady ? g_ClientCtx.SteamController() : nullptr;
}

S_API ISteamFriends* S_CALLTYPE SteamFriends()
{
	EnsureSpacewarBaseAppId();
	UCOLOG("[UCOnline2] SteamFriends\r\n");
	return g_bClientReady ? g_ClientCtx.SteamFriends() : nullptr;
}

S_API ISteamClient* S_CALLTYPE SteamGameServerSteamClient()
{
	EnsureSpacewarBaseAppId();
	UCOLOG("[UCOnline2] SteamGameServerSteamClient\r\n");
	return g_bServerReady ? g_ServerCtx.SteamClient() : nullptr;
}

S_API ISteamGameServer* S_CALLTYPE SteamGameServer()
{
	EnsureSpacewarBaseAppId();
	UCOLOG("[UCOnline2] SteamGameServer\r\n");
	return g_bServerReady ? g_ServerCtx.SteamGameServer() : nullptr;
}

S_API ISteamApps* S_CALLTYPE SteamGameServerApps()
{
	EnsureSpacewarBaseAppId();
	UCOLOG("[UCOnline2] SteamGameServerApps\r\n");
	return g_bServerReady ? g_ServerCtx.SteamApps() : nullptr;
}

S_API ISteamHTTP* S_CALLTYPE SteamGameServerHTTP()
{
	EnsureSpacewarBaseAppId();
	UCOLOG("[UCOnline2] SteamGameServerHTTP\r\n");
	return g_bServerReady ? g_ServerCtx.SteamHTTP() : nullptr;
}

S_API ISteamInventory* S_CALLTYPE SteamGameServerInventory()
{
	EnsureSpacewarBaseAppId();
	UCOLOG("[UCOnline2] SteamGameServerInventory\r\n");
	return g_bServerReady ? g_ServerCtx.SteamInventory() : nullptr;
}

S_API ISteamNetworking* S_CALLTYPE SteamGameServerNetworking()
{
	EnsureSpacewarBaseAppId();
	UCOLOG("[UCOnline2] SteamGameServerNetworking\r\n");
	return g_bServerReady ? g_ServerCtx.SteamGameServerNetworking() : nullptr;
}

S_API ISteamGameServerStats* S_CALLTYPE SteamGameServerStats()
{
	EnsureSpacewarBaseAppId();
	UCOLOG("[UCOnline2] SteamGameServerStats\r\n");
	return g_bServerReady ? g_ServerCtx.SteamGameServerStats() : nullptr;
}

S_API ISteamUGC* S_CALLTYPE SteamGameServerUGC()
{
	UCOLOG("[UCOnline2] SteamGameServerUGC (WorkshopAppId=5099290)\r\n");
	ScopedWorkshopOnlyAppId workshopGuard;
	ISteamUGC* ugc = g_bServerReady ? g_ServerCtx.SteamUGC() : nullptr;
	HookUgcVtableOnce(ugc);
	return ugc;
}

S_API ISteamUtils* S_CALLTYPE SteamGameServerUtils()
{
	EnsureSpacewarBaseAppId();
	UCOLOG("[UCOnline2] SteamGameServerUtils\r\n");
	return g_bServerReady ? g_ServerCtx.SteamGameServerUtils() : nullptr;
}

S_API ISteamGameSearch* S_CALLTYPE SteamGameSearch()
{
	EnsureSpacewarBaseAppId();
	UCOLOG("[UCOnline2] SteamGameSearch\r\n");
	return g_bClientReady ? g_ClientCtx.SteamGameSearch() : nullptr;
}

S_API ISteamHTMLSurface* S_CALLTYPE SteamHTMLSurface()
{
	EnsureSpacewarBaseAppId();
	UCOLOG("[UCOnline2] SteamHTMLSurface\r\n");
	return g_bClientReady ? g_ClientCtx.SteamHTMLSurface() : nullptr;
}

S_API ISteamHTTP* S_CALLTYPE SteamHTTP()
{
	EnsureSpacewarBaseAppId();
	UCOLOG("[UCOnline2] SteamHTTP\r\n");
	return g_bClientReady ? g_ClientCtx.SteamHTTP() : nullptr;
}

S_API ISteamInput* S_CALLTYPE SteamInput()
{
	EnsureSpacewarBaseAppId();
	UCOLOG("[UCOnline2] SteamInput\r\n");
	return g_bClientReady ? g_ClientCtx.SteamInput() : nullptr;
}

S_API ISteamInventory* S_CALLTYPE SteamInventory()
{
	EnsureSpacewarBaseAppId();
	UCOLOG("[UCOnline2] SteamInventory\r\n");
	return g_bClientReady ? g_ClientCtx.SteamInventory() : nullptr;
}

S_API ISteamMatchmaking* S_CALLTYPE SteamMatchmaking()
{
	EnsureSpacewarBaseAppId();
	UCOLOG("[UCOnline2] SteamMatchmaking\r\n");
	return g_bClientReady ? g_ClientCtx.SteamMatchmaking() : nullptr;
}

S_API ISteamMatchmakingServers* S_CALLTYPE SteamMatchmakingServers()
{
	EnsureSpacewarBaseAppId();
	UCOLOG("[UCOnline2] SteamMatchmakingServers\r\n");
	return g_bClientReady ? g_ClientCtx.SteamMatchmakingServers() : nullptr;
}

S_API ISteamMusic* S_CALLTYPE SteamMusic()
{
	EnsureSpacewarBaseAppId();
	UCOLOG("[UCOnline2] SteamMusic\r\n");
	return g_bClientReady ? g_ClientCtx.SteamMusic() : nullptr;
}

S_API ISteamMusicRemote* S_CALLTYPE SteamMusicRemote()
{
	EnsureSpacewarBaseAppId();
	UCOLOG("[UCOnline2] SteamMusicRemote\r\n");
	return &s_MusicRemoteStub;
}

S_API ISteamNetworking* S_CALLTYPE SteamNetworking()
{
	EnsureSpacewarBaseAppId();
	UCOLOG("[UCOnline2] SteamNetworking\r\n");
	return g_bClientReady ? g_ClientCtx.SteamNetworking() : nullptr;
}

S_API ISteamParentalSettings* S_CALLTYPE SteamParentalSettings()
{
	EnsureSpacewarBaseAppId();
	UCOLOG("[UCOnline2] SteamParentalSettings\r\n");
	return g_bClientReady ? g_ClientCtx.SteamParentalSettings() : nullptr;
}

S_API ISteamParties* S_CALLTYPE SteamParties()
{
	EnsureSpacewarBaseAppId();
	UCOLOG("[UCOnline2] SteamParties\r\n");
	return g_bClientReady ? g_ClientCtx.SteamParties() : nullptr;
}

S_API ISteamRemotePlay* S_CALLTYPE SteamRemotePlay()
{
	EnsureSpacewarBaseAppId();
	UCOLOG("[UCOnline2] SteamRemotePlay\r\n");
	return g_bClientReady ? g_ClientCtx.SteamRemotePlay() : nullptr;
}

S_API ISteamRemoteStorage* S_CALLTYPE SteamRemoteStorage()
{
	EnsureSpacewarBaseAppId();
	UCOLOG("[UCOnline2] SteamRemoteStorage\r\n");
	return g_bClientReady ? g_ClientCtx.SteamRemoteStorage() : nullptr;
}

S_API ISteamScreenshots* S_CALLTYPE SteamScreenshots()
{
	EnsureSpacewarBaseAppId();
	UCOLOG("[UCOnline2] SteamScreenshots\r\n");
	return g_bClientReady ? g_ClientCtx.SteamScreenshots() : nullptr;
}

S_API ISteamUGC* S_CALLTYPE SteamUGC()
{
	UCOLOG("[UCOnline2] SteamUGC (WorkshopAppId=5099290)\r\n");
	ScopedWorkshopOnlyAppId workshopGuard;
	ISteamUGC* ugc = g_bClientReady ? g_ClientCtx.SteamUGC() : nullptr;
	HookUgcVtableOnce(ugc);
	return ugc;
}

S_API ISteamUser* S_CALLTYPE SteamUser()
{
	EnsureSpacewarBaseAppId();
	UCOLOG("[UCOnline2] SteamUser\r\n");
	if (CSteamUserStub::IsEmulateTicketEnabled())
		return &s_UserStub;
	return g_bClientReady ? g_ClientCtx.SteamUser() : nullptr;
}

S_API ISteamUserStats* S_CALLTYPE SteamUserStats()
{
	EnsureSpacewarBaseAppId();
	UCOLOG("[UCOnline2] SteamUserStats\r\n");
	return g_bClientReady ? g_ClientCtx.SteamUserStats() : nullptr;
}

S_API ISteamUtils* S_CALLTYPE SteamUtils()
{
	EnsureSpacewarBaseAppId();
	UCOLOG("[UCOnline2] SteamUtils\r\n");
	return g_bClientReady ? g_ClientCtx.SteamUtils() : nullptr;
}

S_API ISteamVideo* S_CALLTYPE SteamVideo()
{
	EnsureSpacewarBaseAppId();
	UCOLOG("[UCOnline2] SteamVideo\r\n");
	return g_bClientReady ? g_ClientCtx.SteamVideo() : nullptr;
}
