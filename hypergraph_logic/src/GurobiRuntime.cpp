#include "GurobiRuntime.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <softpub.h>
#include <wintrust.h>
// The signature check (signedByGurobi) needs WinTrust and Crypt32. Asked for here as well as
// in CMake, so any target that compiles this file links them.
#ifdef _MSC_VER
#pragma comment(lib, "wintrust.lib")
#pragma comment(lib, "crypt32.lib")
#endif
#define GRB_CALL __stdcall
#else
#include <cstdlib>
#include <dlfcn.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
// Without this, AssertMacros.h (pulled in by the Security framework) defines macros such as
// check() and require().
#define __ASSERT_MACROS_DEFINE_VERSIONS_WITHOUT_UNDERSCORES 0
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#endif
#define GRB_CALL
#endif

namespace hypergraph_logic {

	namespace {

		namespace fs = std::filesystem;

		// Opaque Gurobi handles.
		struct GrbEnv;
		struct GrbModel;

		using GrbCallback = int(GRB_CALL*)(GrbModel* model, void* cbdata, int where, void* usrdata);

		// The Gurobi C functions used here, with the signatures of gurobi_c.h
		// (unchanged since Gurobi 9.0).
		struct Api {
			void(GRB_CALL* version)(int* major, int* minor, int* technical);
			int(GRB_CALL* emptyenvinternal)(GrbEnv** envP, int major, int minor, int technical);
			int(GRB_CALL* startenv)(GrbEnv* env);
			void(GRB_CALL* freeenv)(GrbEnv* env);
			int(GRB_CALL* setintparam)(GrbEnv* env, const char* name, int value);
			int(GRB_CALL* setdblparam)(GrbEnv* env, const char* name, double value);
			int(GRB_CALL* newmodel)(GrbEnv* env, GrbModel** modelP, const char* name, int numvars,
				double* obj, double* lb, double* ub, char* vtype, char** varnames);
			GrbEnv*(GRB_CALL* getenv)(GrbModel* model);
			int(GRB_CALL* addrangeconstr)(GrbModel* model, int numnz, int* cind, double* cval,
				double lower, double upper, const char* name);
			int(GRB_CALL* setintattr)(GrbModel* model, const char* name, int value);
			int(GRB_CALL* getintattr)(GrbModel* model, const char* name, int* valueP);
			int(GRB_CALL* getdblattr)(GrbModel* model, const char* name, double* valueP);
			int(GRB_CALL* setdblattrarray)(GrbModel* model, const char* name, int first, int len, double* values);
			int(GRB_CALL* getdblattrarray)(GrbModel* model, const char* name, int first, int len, double* values);
			int(GRB_CALL* setcallbackfunc)(GrbModel* model, GrbCallback cb, void* usrdata);
			int(GRB_CALL* optimize)(GrbModel* model);
			void(GRB_CALL* terminate)(GrbModel* model);
			int(GRB_CALL* freemodel)(GrbModel* model);
		};

		// Gurobi's own constants (gurobi_c.h).
		constexpr double GRB_INFINITY = 1e100;
		constexpr int GRB_MINIMIZE = 1;
		constexpr int GRB_OPTIMAL = 2;
		constexpr int GRB_TIME_LIMIT = 9;
		constexpr int GRB_SUBOPTIMAL = 13;
		constexpr double INPUT_INFINITY = 1e30; // HiGHS' infinity, used by the models handed in

		// ── Finding the library ────────────────────────────────────────────────

#ifdef _WIN32
		constexpr const char* LIB_PREFIX = "gurobi";
		constexpr const char* LIB_SUFFIX = ".dll";
		constexpr const char* HOME_SUBDIR = "bin";
		constexpr wchar_t PATH_SEPARATOR = L';';
#else
		constexpr const char* LIB_PREFIX = "libgurobi";
#ifdef __APPLE__
		constexpr const char* LIB_SUFFIX = ".dylib";
#else
		constexpr const char* LIB_SUFFIX = ".so";
#endif
		constexpr const char* HOME_SUBDIR = "lib";
		constexpr char PATH_SEPARATOR = ':';
#endif

		// The version encoded in a Gurobi library's name (gurobi130.dll -> 130),
		// or -1 for any other file (Gurobi130.NET.dll, gurobi_c++.dll, ...).
		int libraryVersion(const fs::path& file) {
			std::string name = file.filename().string();
			std::transform(name.begin(), name.end(), name.begin(),
				[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			const std::string prefix = LIB_PREFIX, suffix = LIB_SUFFIX;
			if (name.size() <= prefix.size() + suffix.size()
				|| name.compare(0, prefix.size(), prefix) != 0
				|| name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0)
				return -1;
			const std::string digits = name.substr(prefix.size(), name.size() - prefix.size() - suffix.size());
			if (digits.size() > 5 || !std::all_of(digits.begin(), digits.end(),
				[](unsigned char c) { return std::isdigit(c) != 0; }))
				return -1;
			return std::stoi(digits);
		}

#ifdef _WIN32
		std::wstring environmentVariable(const wchar_t* name) {
			const DWORD size = GetEnvironmentVariableW(name, nullptr, 0);
			if (size == 0) return {};
			std::wstring value(size, L'\0');
			value.resize(GetEnvironmentVariableW(name, value.data(), size));
			return value;
		}
#else
		std::string environmentVariable(const char* name) {
			const char* value = std::getenv(name);
			return value ? value : "";
		}
#endif

		// Where to look: GUROBI_HOME's library folder (empty when not set) and
		// the folders of the search path.
		struct Folders {
			fs::path home;
			std::vector<fs::path> path;
		};

		Folders searchFolders() {
#ifdef _WIN32
			const auto home = environmentVariable(L"GUROBI_HOME");
			const auto path = environmentVariable(L"PATH");
#else
			const auto home = environmentVariable("GUROBI_HOME");
#ifdef __APPLE__
			const auto path = environmentVariable("DYLD_LIBRARY_PATH");
#else
			const auto path = environmentVariable("LD_LIBRARY_PATH");
#endif
#endif
			// Only absolute folders: a relative one (".", "bin", or an empty entry,
			// which some loaders read as ".") is relative to whatever the current
			// folder happens to be, such as the folder a project was opened from.
			Folders folders;
			if (!home.empty() && fs::path(home).is_absolute()) folders.home = fs::path(home) / HOME_SUBDIR;
			size_t from = 0;
			while (from <= path.size()) {
				size_t to = path.find(PATH_SEPARATOR, from);
				if (to == path.npos) to = path.size();
				if (to > from) {
					fs::path folder(path.substr(from, to - from));
					if (folder.is_absolute()) folders.path.push_back(std::move(folder));
				}
				from = to + 1;
			}
			return folders;
		}

		// Every Gurobi library found, best first: those in GUROBI_HOME before
		// the rest (it names the installation in use), newest versions first.
		std::vector<fs::path> candidateLibraries() {
			struct Found { bool in_home; int version; fs::path file; };
			std::vector<Found> found;
			auto scan = [&](const fs::path& folder, bool in_home) {
				std::error_code ec;
				for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
					const int version = libraryVersion(it->path());
					if (version >= 0) found.push_back({ in_home, version, it->path() });
				}
			};
			const Folders folders = searchFolders();
			if (!folders.home.empty()) scan(folders.home, true);
			for (const fs::path& folder : folders.path) scan(folder, false);

			std::stable_sort(found.begin(), found.end(), [](const Found& a, const Found& b) {
				if (a.in_home != b.in_home) return a.in_home;
				return a.version > b.version;
			});
			std::vector<fs::path> files;
			for (const Found& f : found) files.push_back(f.file);
			return files;
		}

		// ── Loading it ─────────────────────────────────────────────────────────

#ifdef _WIN32
		// Whether Windows trusts `file`'s Authenticode signature and it was made
		// by Gurobi Optimization (the name its libraries are signed with). The
		// check works offline: revocation is not looked up, and the signature's
		// timestamp keeps it valid after the certificate expires.
		bool signedByGurobi(const fs::path& file) {
			WINTRUST_FILE_INFO file_info{};
			file_info.cbStruct = sizeof(file_info);
			file_info.pcwszFilePath = file.c_str();

			GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
			WINTRUST_DATA data{};
			data.cbStruct = sizeof(data);
			data.dwUIChoice = WTD_UI_NONE;
			data.fdwRevocationChecks = WTD_REVOKE_NONE;
			data.dwUnionChoice = WTD_CHOICE_FILE;
			data.pFile = &file_info;
			data.dwStateAction = WTD_STATEACTION_VERIFY;
			data.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL;

			bool trusted = false;
			if (WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data) == ERROR_SUCCESS) {
				CRYPT_PROVIDER_DATA* provider = WTHelperProvDataFromStateData(data.hWVTStateData);
				CRYPT_PROVIDER_SGNR* signer = provider ? WTHelperGetProvSignerFromChain(provider, 0, FALSE, 0) : nullptr;
				CRYPT_PROVIDER_CERT* cert = signer ? WTHelperGetProvCertFromChain(signer, 0) : nullptr;
				if (cert && cert->pCert) {
					wchar_t name[256] = {};
					CertGetNameStringW(cert->pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, name, 256);
					trusted = std::wstring_view(name).starts_with(L"Gurobi Optimization");
				}
			}
			data.dwStateAction = WTD_STATEACTION_CLOSE;
			WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
			return trusted;
		}
#else
		// Whether only root or this user can have put `path` there or changed it: it
		// belongs to one of them and nobody else (group, others) may write to it.
		bool ownedSafely(const fs::path& path) {
			struct stat info {};
			if (stat(path.c_str(), &info) != 0) return false;
			if (info.st_uid != 0 && info.st_uid != geteuid()) return false;
			return (info.st_mode & (S_IWGRP | S_IWOTH)) == 0;
		}

		// Whether nobody but root or this user can replace what folder holds: it is
		// owned safely, or (like /tmp) owned by root with the sticky bit, where
		// others may add entries but not rename or remove anyone else's.
		bool folderHoldsSafely(const fs::path& folder) {
			if (ownedSafely(folder)) return true;
			struct stat info {};
			return stat(folder.c_str(), &info) == 0 && info.st_uid == 0 && (info.st_mode & S_ISVTX) != 0;
		}

		// The library to load for `file`, with its links resolved, if it is owned
		// safely, as is its folder, and every folder above it holds safely (as
		// ssh checks a key's path): otherwise someone else could replace the
		// library, its folder, or a folder on the way. Nothing if not. Libraries
		// carry no signature on Linux, so this is what keeps another user from
		// putting one in a folder of the search path. The resolved path is what
		// gets loaded, so a link cannot be pointed elsewhere between the check
		// and the load.
		std::optional<fs::path> safeLibrary(const fs::path& file) {
			std::error_code ec;
			const fs::path real = fs::canonical(file, ec);
			if (ec || !ownedSafely(real) || !ownedSafely(real.parent_path())) return std::nullopt;
			for (fs::path folder = real.parent_path().parent_path(); ; folder = folder.parent_path()) {
				if (!folderHoldsSafely(folder)) return std::nullopt;
				if (folder == folder.parent_path()) break; // the root
			}
			return real;
		}
#ifdef __APPLE__
		// Whether macOS validates `file`'s code signature as a Developer ID one of
		// Gurobi Optimization (the organization its certificate names).
		// TO CONFIRM on a Mac with Gurobi installed: that
		//   codesign -dv --verbose=4 $GUROBI_HOME/lib/libgurobi<version>.dylib
		// lists "Authority=Developer ID Application: Gurobi Optimization...". If the
		// library is not signed that way, this refuses it and HiGHS is used.
		bool signedByGurobi(const fs::path& file) {
			const std::string native = file.native();
			CFURLRef url = CFURLCreateFromFileSystemRepresentation(kCFAllocatorDefault,
				reinterpret_cast<const UInt8*>(native.c_str()), static_cast<CFIndex>(native.size()), false);
			if (!url) return false;
			SecStaticCodeRef code = nullptr;
			SecRequirementRef requirement = nullptr;
			bool trusted = false;
			if (SecStaticCodeCreateWithPath(url, kSecCSDefaultFlags, &code) == errSecSuccess
				&& SecRequirementCreateWithString(
					CFSTR("anchor apple generic and certificate leaf[subject.O] = \"Gurobi Optimization*\""),
					kSecCSDefaultFlags, &requirement) == errSecSuccess)
				trusted = SecStaticCodeCheckValidity(code, kSecCSCheckAllArchitectures, requirement) == errSecSuccess;
			if (requirement) CFRelease(requirement);
			if (code) CFRelease(code);
			CFRelease(url);
			return trusted;
		}
#endif
#endif

		struct Loaded {
			Api api;
			int major, minor, technical;
		};

		// Opens `file` and resolves every function of Api; nothing if any is
		// missing (a Gurobi older than 9.0, or not Gurobi at all).
		std::optional<Loaded> load(const fs::path& file) {
#ifdef _WIN32
			if (!signedByGurobi(file)) return std::nullopt;
			// Its own folder first, so the library's dependencies next to it are found.
			HMODULE handle = LoadLibraryExW(file.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
			if (!handle) return std::nullopt;
			auto symbol = [&](const char* name) { return reinterpret_cast<void*>(GetProcAddress(handle, name)); };
			auto close = [&] { FreeLibrary(handle); };
#else
			const std::optional<fs::path> library = safeLibrary(file);
			if (!library) return std::nullopt;
#ifdef __APPLE__
			if (!signedByGurobi(*library)) return std::nullopt;
#endif
			void* handle = dlopen(library->c_str(), RTLD_NOW | RTLD_LOCAL);
			if (!handle) return std::nullopt;
			auto symbol = [&](const char* name) { return dlsym(handle, name); };
			auto close = [&] { dlclose(handle); };
#endif
			Loaded loaded{};
			bool complete = true;
			auto resolve = [&](auto& fn, const char* name) {
				void* address = symbol(name);
				if (!address) complete = false;
				fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(address);
			};
			Api& a = loaded.api;
			resolve(a.version, "GRBversion");
			resolve(a.emptyenvinternal, "GRBemptyenvinternal");
			resolve(a.startenv, "GRBstartenv");
			resolve(a.freeenv, "GRBfreeenv");
			resolve(a.setintparam, "GRBsetintparam");
			resolve(a.setdblparam, "GRBsetdblparam");
			resolve(a.newmodel, "GRBnewmodel");
			resolve(a.getenv, "GRBgetenv");
			resolve(a.addrangeconstr, "GRBaddrangeconstr");
			resolve(a.setintattr, "GRBsetintattr");
			resolve(a.getintattr, "GRBgetintattr");
			resolve(a.getdblattr, "GRBgetdblattr");
			resolve(a.setdblattrarray, "GRBsetdblattrarray");
			resolve(a.getdblattrarray, "GRBgetdblattrarray");
			resolve(a.setcallbackfunc, "GRBsetcallbackfunc");
			resolve(a.optimize, "GRBoptimize");
			resolve(a.terminate, "GRBterminate");
			resolve(a.freemodel, "GRBfreemodel");
			if (!complete) {
				close();
				return std::nullopt;
			}
			// Kept loaded for the rest of the process.
			a.version(&loaded.major, &loaded.minor, &loaded.technical);
			return loaded;
		}

		// The Gurobi in use, loaded on first need (thread-safe); null if none.
		const Loaded* gurobi() {
			static const std::optional<Loaded> loaded = [] {
				for (const fs::path& file : candidateLibraries())
					if (auto l = load(file)) return l;
				return std::optional<Loaded>();
				}();
			return loaded ? &*loaded : nullptr;
		}

		// A started (licensed) environment that prints nothing, or null. The
		// library is told its own version, which is what it checks.
		GrbEnv* startEnvironment(const Loaded& g) {
			GrbEnv* env = nullptr;
			if (g.api.emptyenvinternal(&env, g.major, g.minor, g.technical) != 0) {
				if (env) g.api.freeenv(env);
				return nullptr;
			}
			g.api.setintparam(env, "OutputFlag", 0);
			if (g.api.startenv(env) != 0) {
				g.api.freeenv(env);
				return nullptr;
			}
			return env;
		}

		// Handed to the callback: what to ask, and whether it said stop.
		struct StopRequest {
			const std::function<bool()>* should_stop;
			bool stopped = false;
		};

		int GRB_CALL stopWhenAsked(GrbModel* model, void*, int, void* usrdata) {
			auto& request = *static_cast<StopRequest*>(usrdata);
			if (!request.stopped && (*request.should_stop)()) {
				request.stopped = true;
				gurobi()->api.terminate(model);
			}
			return 0;
		}

		// Whether `x` meets every bound, integrality and row of `mip`.
		bool isFeasible(const GurobiMip& mip, const std::vector<double>& x) {
			constexpr double TOL = 1e-6;
			for (size_t i = 0; i < x.size(); ++i) {
				if (x[i] < mip.lower[i] - TOL || x[i] > mip.upper[i] + TOL) return false;
				if (mip.binary[i] && std::abs(x[i] - std::round(x[i])) > TOL) return false;
			}
			for (const GurobiRow& row : mip.rows) {
				double sum = 0.0;
				for (int k = 0; k < row.size; ++k) sum += row.value[k] * x[row.index[k]];
				if (sum < row.lower - TOL || sum > row.upper + TOL) return false;
			}
			return true;
		}

		double clampInfinity(double v) {
			if (v <= -INPUT_INFINITY) return -GRB_INFINITY;
			if (v >= INPUT_INFINITY) return GRB_INFINITY;
			return v;
		}

	} // namespace

	GurobiStatus gurobiStatus() {
		static const GurobiStatus status = [] {
			const Loaded* g = gurobi();
			if (!g) return GurobiStatus::NotInstalled;
			GrbEnv* env = startEnvironment(*g);
			if (!env) return GurobiStatus::NoLicense;
			g->api.freeenv(env);
			return GurobiStatus::Ready;
			}();
		return status;
	}

	namespace {
		std::atomic<bool> gurobi_allowed{ true };
	}

	void setGurobiAllowed(bool allowed) {
		gurobi_allowed = allowed;
	}

	bool gurobiInUse() {
		return gurobi_allowed && gurobiStatus() == GurobiStatus::Ready;
	}

	std::string gurobiVersion() {
		const Loaded* g = gurobi();
		if (!g) return {};
		return std::to_string(g->major) + "." + std::to_string(g->minor) + "." + std::to_string(g->technical);
	}

	GurobiSolution solveMipWithGurobi(const GurobiMip& mip) {
		GurobiSolution result;
		if (!gurobiInUse()) return result;
		const Loaded& g = *gurobi();
		const Api& api = g.api;

		GrbEnv* env = startEnvironment(g);
		if (!env) return result;
		GrbModel* model = nullptr;

		const int n = static_cast<int>(mip.lower.size());
		std::vector<double> lower(n), upper(n), cost(mip.cost);
		std::vector<char> type(n);
		for (int i = 0; i < n; ++i) {
			lower[i] = clampInfinity(mip.lower[i]);
			upper[i] = clampInfinity(mip.upper[i]);
			type[i] = mip.binary[i] ? 'B' : 'C';
		}
		std::vector<double> start(mip.start);

		bool ok = api.newmodel(env, &model, "mip", n, cost.data(), lower.data(), upper.data(), type.data(), nullptr) == 0;
		if (ok) {
			// The model works on its own copy of the environment.
			GrbEnv* model_env = api.getenv(model);
			api.setintparam(model_env, "OutputFlag", 0);
			if (mip.time_limit >= 0.0) ok = api.setdblparam(model_env, "TimeLimit", mip.time_limit) == 0;
		}
		for (size_t r = 0; ok && r < mip.rows.size(); ++r) {
			const GurobiRow& row = mip.rows[r];
			ok = api.addrangeconstr(model, row.size, const_cast<int*>(row.index), const_cast<double*>(row.value),
				clampInfinity(row.lower), clampInfinity(row.upper), nullptr) == 0;
		}
		if (ok) ok = api.setintattr(model, "ModelSense", GRB_MINIMIZE) == 0;
		if (ok && static_cast<int>(start.size()) == n && n > 0)
			ok = api.setdblattrarray(model, "Start", 0, n, start.data()) == 0;
		StopRequest stop{ &mip.should_stop };
		if (ok && mip.should_stop) ok = api.setcallbackfunc(model, &stopWhenAsked, &stop) == 0;
		if (ok) ok = api.optimize(model) == 0;

		if (ok) {
			int status = 0, solutions = 0;
			api.getintattr(model, "Status", &status);
			api.getintattr(model, "SolCount", &solutions);
			if (status == GRB_OPTIMAL || status == GRB_SUBOPTIMAL || solutions > 0) {
				result.x.resize(n);
				if (n == 0 || api.getdblattrarray(model, "X", 0, n, result.x.data()) == 0) {
					api.getdblattr(model, "ObjVal", &result.objective);
					result.success = true;
				}
				else {
					result.x.clear();
				}
			}
			else if (status == GRB_TIME_LIMIT) {
				result.out_of_time = true;
			}
		}

		// Stopped on request before Gurobi even took in the warm start (it can
		// be told to stop before its first look at it): the warm start is then
		// still the best order known, as HiGHS would hand back.
		if (ok && !result.success && stop.stopped && static_cast<int>(mip.start.size()) == n && isFeasible(mip, mip.start)) {
			result.x = mip.start;
			result.objective = 0.0;
			for (int i = 0; i < n; ++i) result.objective += mip.cost[i] * mip.start[i];
			result.success = true;
		}

		if (model) api.freemodel(model);
		api.freeenv(env);
		return result;
	}

} // namespace hypergraph_logic
