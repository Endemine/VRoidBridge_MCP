// VRoidBridge.dll - native Bruecke in VRoid Studio (Unity IL2CPP)
// Spricht ueber eine Windows-Named-Pipe (\\.\pipe\vroidbridge) mit dem
// Python-MCP-Server und ruft Managed-Methoden ueber die IL2CPP-API auf.
//
// Getestet mit VRoid Studio 2.17.1 (Unity 6000.0.62f1, IL2CPP, x64).
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <string>

// ---- IL2CPP-Funktionszeiger (werden dynamisch aus GameAssembly.dll geholt) ----
typedef void* (*fn_domain_get)();
typedef void* (*fn_thread_attach)(void* domain);
typedef const void* (*fn_class_from_name)(const void* image, const char* ns, const char* name);
typedef const void* (*fn_class_get_method_from_name)(const void* klass, const char* name, int args);
typedef void* (*fn_runtime_invoke)(const void* method, void* obj, void** params, void** exc);
typedef const void* (*fn_domain_get_assemblies)(const void* domain, size_t* count);
typedef const void* (*fn_assembly_get_image)(const void* assembly);
typedef const char* (*fn_image_get_name)(const void* image);
typedef void* (*fn_gchandle_new)(void* obj, int pinned);
typedef void* (*fn_string_new)(const char* utf8);
typedef const void* (*fn_class_get_name)(const void* klass);
typedef const void* (*fn_class_get_nested_types)(const void* klass, void** iter);
typedef void* (*fn_field_static_get_value)(const void* field, void* value);
typedef const void* (*fn_class_get_field_from_name)(const void* klass, const char* name);

static fn_domain_get p_domain_get;
static fn_thread_attach p_thread_attach;
static fn_class_from_name p_class_from_name;
static fn_class_get_method_from_name p_class_get_method_from_name;
static fn_runtime_invoke p_runtime_invoke;
static fn_domain_get_assemblies p_domain_get_assemblies;
static fn_assembly_get_image p_assembly_get_image;
static fn_image_get_name p_image_get_name;
static fn_gchandle_new p_gchandle_new;
static fn_string_new p_string_new;
static fn_class_get_name p_class_get_name;
static fn_class_get_nested_types p_class_get_nested_types;
static fn_field_static_get_value p_field_static_get_value;
static fn_class_get_field_from_name p_class_get_field_from_name;

static HMODULE g_gameassembly;
static void* g_domain;
static void* g_runinbg_scope;      // GCHandle auf das Scope-Objekt (am Leben halten)

static std::string g_out;

static void out_append(const char* s) { g_out += s; }

static bool resolve_exports()
{
	if (g_gameassembly) return true;
	g_gameassembly = GetModuleHandleW(L"GameAssembly.dll");
	if (!g_gameassembly) return false;
	p_domain_get = (fn_domain_get)GetProcAddress(g_gameassembly, "il2cpp_domain_get");
	p_thread_attach = (fn_thread_attach)GetProcAddress(g_gameassembly, "il2cpp_thread_attach");
	p_class_from_name = (fn_class_from_name)GetProcAddress(g_gameassembly, "il2cpp_class_from_name");
	p_class_get_method_from_name = (fn_class_get_method_from_name)GetProcAddress(g_gameassembly, "il2cpp_class_get_method_from_name");
	p_runtime_invoke = (fn_runtime_invoke)GetProcAddress(g_gameassembly, "il2cpp_runtime_invoke");
	p_domain_get_assemblies = (fn_domain_get_assemblies)GetProcAddress(g_gameassembly, "il2cpp_domain_get_assemblies");
	p_assembly_get_image = (fn_assembly_get_image)GetProcAddress(g_gameassembly, "il2cpp_assembly_get_image");
	p_image_get_name = (fn_image_get_name)GetProcAddress(g_gameassembly, "il2cpp_image_get_name");
	p_gchandle_new = (fn_gchandle_new)GetProcAddress(g_gameassembly, "il2cpp_gchandle_new");
	p_string_new = (fn_string_new)GetProcAddress(g_gameassembly, "il2cpp_string_new");
	p_class_get_name = (fn_class_get_name)GetProcAddress(g_gameassembly, "il2cpp_class_get_name");
	p_class_get_nested_types = (fn_class_get_nested_types)GetProcAddress(g_gameassembly, "il2cpp_class_get_nested_types");
	p_class_get_field_from_name = (fn_class_get_field_from_name)GetProcAddress(g_gameassembly, "il2cpp_class_get_field_from_name");
	p_field_static_get_value = (fn_field_static_get_value)GetProcAddress(g_gameassembly, "il2cpp_field_static_get_value");
	if (!p_domain_get || !p_thread_attach || !p_class_from_name || !p_class_get_method_from_name ||
		!p_runtime_invoke || !p_domain_get_assemblies || !p_assembly_get_image || !p_image_get_name)
		return false;
	g_domain = p_domain_get();
	if (!g_domain) return false;
	p_thread_attach(g_domain);
	return true;
}

// Klasse in allen geladenen Images suchen
static const void* find_class(const char* ns, const char* name)
{
	if (!resolve_exports()) return nullptr;
	size_t count = 0;
	const void* const* asms = (const void* const*)p_domain_get_assemblies(g_domain, &count);
	for (size_t i = 0; i < count; ++i) {
		const void* img = p_assembly_get_image(asms[i]);
		if (!img) continue;
		const void* k = p_class_from_name(img, ns, name);
		if (k) return k;
	}
	return nullptr;
}

// Verschachtelte Klasse in einer Klasse suchen (z.B. UserInput -> PointerEventEmulator)
static const void* find_nested_class(const char* ns, const char* outer, const char* nested)
{
	const void* outer_cls = find_class(ns, outer);
	if (!outer_cls || !p_class_get_nested_types) return nullptr;
	void* iter = nullptr;
	const void* t = nullptr;
	while ((t = p_class_get_nested_types(outer_cls, &iter)) != nullptr) {
		if (p_class_get_name) {
			const char* n = (const char*)p_class_get_name(t);
			if (n && strcmp(n, nested) == 0) return t;
		}
	}
	return nullptr;
}

static const void* find_method(const char* ns, const char* klass, const char* name, int args)
{
	const void* k = find_class(ns, klass);
	if (!k) return nullptr;
	return p_class_get_method_from_name(k, name, args);
}

// ---- Befehle ----
static void cmd_ping()
{
	out_append("{\"ok\":true,\"msg\":\"pong\"}");
}

// Hintergrundbetrieb: RunInBackgroundUtil.EnableRunInBackgroundScoped() aufrufen
// und das zurueckgegebene Scope-Objekt per GCHandle am Leben halten.
static void cmd_runinbg(int enable)
{
	if (!resolve_exports()) { out_append("{\"ok\":false,\"error\":\"il2cpp exports missing\"}"); return; }
	if (enable) {
		const void* m = find_method("VRoid.UI.Util", "RunInBackgroundUtil", "EnableRunInBackgroundScoped", 0);
		if (!m) { out_append("{\"ok\":false,\"error\":\"EnableRunInBackgroundScoped not found\"}"); return; }
		void* exc = nullptr;
		void* obj = p_runtime_invoke(m, nullptr, nullptr, &exc);
		if (exc) { out_append("{\"ok\":false,\"error\":\"exception thrown\"}"); return; }
		if (obj && p_gchandle_new) {
			g_runinbg_scope = p_gchandle_new(obj, 0);
		}
		out_append("{\"ok\":true,\"scope\":"); out_append(obj ? "true" : "false"); out_append("}");
	} else {
		out_append("{\"ok\":true,\"note\":\"disable via scope dispose not implemented\"}");
	}
}

static void cmd_getruninbg()
{
	if (!resolve_exports()) { out_append("{\"ok\":false,\"error\":\"il2cpp exports missing\"}"); return; }
	const void* m = find_method("UnityEngine", "Application", "get_runInBackground", 0);
	if (!m) { out_append("{\"ok\":false,\"error\":\"get_runInBackground not found\"}"); return; }
	void* exc = nullptr;
	void* boxed = p_runtime_invoke(m, nullptr, nullptr, &exc);
	if (exc || !boxed) { out_append("{\"ok\":false,\"error\":\"invoke failed\"}"); return; }
	// Il2CppObject: [klass ptr][monitor][value byte]
	bool val = *(bool*)((char*)boxed + 0x10);
	out_append(val ? "{\"ok\":true,\"runInBackground\":true}" : "{\"ok\":true,\"runInBackground\":false}");
}

// Unity-Sync-Context auf den aktuellen Thread setzen, damit asynchrone UI-Fortsetzungen
// auf den Unity-Hauptthread zurueckgepostet werden statt auf diesem Pipe-Thread zu laufen.
static void ensure_sync_context()
{
	if (!resolve_exports()) return;
	const void* k = find_class("VRoid.UI.Util", "RunInBackgroundUtil");
	if (!k) return;
	const void* f = p_class_get_field_from_name ? p_class_get_field_from_name(k, "s_synchronizationContext") : nullptr;
	if (!f) return;
	void* ctx = nullptr;
	p_field_static_get_value(f, &ctx);
	if (!ctx) return;
	const void* sc = find_class("System.Threading", "SynchronizationContext");
	if (!sc) return;
	const void* m = p_class_get_method_from_name(sc, "SetSynchronizationContext", 1);
	if (!m) return;
	void* params[1] = { ctx };
	void* exc = nullptr;
	p_runtime_invoke(m, nullptr, params, &exc);
}

// UI-Click ueber UserInput+PointerEventEmulator.EmitOnClickEvent(x, y, button)
static void cmd_uiclick(int x, int y, int button)
{
	if (!resolve_exports()) { out_append("{\"ok\":false,\"error\":\"il2cpp exports missing\"}"); return; }
	ensure_sync_context();
	const void* k = find_nested_class("VRoid.UI", "UserInput", "PointerEventEmulator");
	if (!k) { out_append("{\"ok\":false,\"error\":\"PointerEventEmulator not found\"}"); return; }
	const void* m = p_class_get_method_from_name(k, "EmitOnClickEvent", 3);
	if (!m) { out_append("{\"ok\":false,\"error\":\"EmitOnClickEvent not found\"}"); return; }
	int ax = x, ay = y, ab = button;
	void* params[3] = { &ax, &ay, &ab };
	void* exc = nullptr;
	void* boxed = p_runtime_invoke(m, nullptr, params, &exc);
	if (exc) { out_append("{\"ok\":false,\"error\":\"exception thrown\"}"); return; }
	bool val = boxed ? *(bool*)((char*)boxed + 0x10) : false;
	out_append(val ? "{\"ok\":true,\"clicked\":true}" : "{\"ok\":true,\"clicked\":false}");
}

// Diagnose: geladene Images und ob die erwarteten Klassen aufloesbar sind
static void cmd_diag()
{
	if (!resolve_exports()) { out_append("{\"ok\":false,\"error\":\"il2cpp exports missing\"}"); return; }
	size_t count = 0;
	const void* const* asms = (const void* const*)p_domain_get_assemblies(g_domain, &count);
	out_append("{\"ok\":true,\"images\":[");
	bool first = true;
	for (size_t i = 0; i < count; ++i) {
		const void* img = p_assembly_get_image(asms[i]);
		if (!img) continue;
		const char* nm = p_image_get_name(img);
		if (!nm) continue;
		if (!first) out_append(",");
		first = false;
		out_append("\""); out_append(nm); out_append("\"");
	}
	out_append("],\"tests\":{");
	const void* ui = find_class("VRoid.UI", "UserInput");
	out_append("\"VRoid.UI/UserInput\":"); out_append(ui ? "true" : "false");
	const void* pe = find_nested_class("VRoid.UI", "UserInput", "PointerEventEmulator");
	out_append(",\"PointerEventEmulator\":"); out_append(pe ? "true" : "false");
	const void* rb = find_class("VRoid.UI.Util", "RunInBackgroundUtil");
	out_append(",\"RunInBackgroundUtil\":"); out_append(rb ? "true" : "false");
	out_append("}}");
}

static void handle_command(const std::string& line)
{
	g_out.clear();
	std::string cmd = line;
	while (!cmd.empty() && (cmd.back() == '\r' || cmd.back() == '\n' || cmd.back() == ' ')) cmd.pop_back();
	if (cmd == "PING") cmd_ping();
	else if (cmd == "RUNINBG") cmd_runinbg(1);
	else if (cmd == "GETRUNINBG") cmd_getruninbg();
	else if (cmd == "DIAG") cmd_diag();
	else if (cmd.rfind("UICLICK ", 0) == 0) {
		int x = 0, y = 0, b = 0;
		sscanf(cmd.c_str() + 8, "%d %d %d", &x, &y, &b);
		cmd_uiclick(x, y, b);
	}
	else out_append("{\"ok\":false,\"error\":\"unknown command\"}");
	g_out += "\n";
}

static HANDLE g_pipe = INVALID_HANDLE_VALUE;

static DWORD WINAPI pipe_thread(LPVOID)
{
	const char* pipeName = "\\\\.\\pipe\\vroidbridge";
	for (;;) {
		g_pipe = CreateNamedPipeA(pipeName,
			PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
			1, 65536, 65536, 0, nullptr);
		if (g_pipe == INVALID_HANDLE_VALUE) { Sleep(500); continue; }
		BOOL connected = ConnectNamedPipe(g_pipe, nullptr) ? TRUE : (GetLastError() == ERROR_PIPE_CONNECTED);
		if (!connected) { CloseHandle(g_pipe); g_pipe = INVALID_HANDLE_VALUE; continue; }
		std::string buf;
		char chunk[4096];
		DWORD read = 0, written = 0;
		for (;;) {
			if (!ReadFile(g_pipe, chunk, sizeof(chunk), &read, nullptr) || read == 0) break;
			buf.append(chunk, read);
			size_t pos;
			while ((pos = buf.find('\n')) != std::string::npos) {
				std::string line = buf.substr(0, pos);
				buf.erase(0, pos + 1);
				handle_command(line);
				WriteFile(g_pipe, g_out.c_str(), (DWORD)g_out.size(), &written, nullptr);
				FlushFileBuffers(g_pipe);
			}
		}
		DisconnectNamedPipe(g_pipe);
		CloseHandle(g_pipe);
		g_pipe = INVALID_HANDLE_VALUE;
	}
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID)
{
	if (reason == DLL_PROCESS_ATTACH) {
		DisableThreadLibraryCalls(hModule);
		HANDLE t = CreateThread(nullptr, 0, pipe_thread, nullptr, 0, nullptr);
		if (t) CloseHandle(t);
	}
	return TRUE;
}
