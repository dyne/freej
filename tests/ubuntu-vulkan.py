"""Verify that the SDL linked into the installed FreeJ can load system Vulkan."""
import ctypes

sdl = ctypes.CDLL("/usr/lib/freej/libfreej.so.2")
sdl.SDL_GetError.restype = ctypes.c_char_p
sdl.SDL_Init.argtypes = [ctypes.c_uint32]
sdl.SDL_Init.restype = ctypes.c_bool
sdl.SDL_Vulkan_LoadLibrary.argtypes = [ctypes.c_char_p]
sdl.SDL_Vulkan_LoadLibrary.restype = ctypes.c_bool
sdl.SDL_Vulkan_GetVkGetInstanceProcAddr.restype = ctypes.c_void_p
sdl.SDL_Vulkan_UnloadLibrary.restype = None
sdl.SDL_Quit.restype = None

SDL_INIT_VIDEO = 0x20
assert sdl.SDL_Init(SDL_INIT_VIDEO), sdl.SDL_GetError()
try:
    assert sdl.SDL_Vulkan_LoadLibrary(None), sdl.SDL_GetError()
    try:
        assert sdl.SDL_Vulkan_GetVkGetInstanceProcAddr(), sdl.SDL_GetError()
    finally:
        sdl.SDL_Vulkan_UnloadLibrary()
finally:
    sdl.SDL_Quit()
print("Installed SDL loaded the system Vulkan loader and resolved vkGetInstanceProcAddr.")
