/* This file is part of the Spring engine (GPL v2 or later), see LICENSE.html */

#include "LuaJitDispatch.h"
#include "lstate.h"

lua_State* LuaJitOpen(lua_Alloc alloc, void* data, bool trace)
{
#ifdef RECOIL_LUAUI_JIT
	// The pinned GC64 build supports our allocator. Keep the JIT control
	// interface entirely on the host side.
	lua_State* L = lj::lua_newstate(alloc, data);
	if (L == nullptr)
		return nullptr;

	constexpr int engineOn = 0x0100;
	constexpr int engineOff = 0x0000;
	if (IsJit(L) && lj::luaJIT_setmode(L, 0, trace ? engineOn : engineOff))
		return L;

	lj::lua_close(L);
#endif
	return nullptr;
}

bool LuaJitState(const lua_State* L)
{
	return IsJit(L);
}

void* LuaContextUserData(const lua_State* L)
{
#ifdef RECOIL_LUAUI_JIT
	if (IsJit(L)) {
		void* ud = nullptr;
		lj::lua_getallocf(const_cast<lua_State*>(L), &ud);
		return ud;
	}
#endif
	return G(L)->ud;
}

bool LuaHasErrorHandler(lua_State* L)
{
	if (!IsJit(L))
		return L->errorJmp != nullptr;

	// The engine also checks call-in results after pcall has returned. A
	// type mismatch there must log a warning, not raise an unprotected error.
	lua_Debug ar;
	return lua_getstack(L, 0, &ar) != 0;
}
