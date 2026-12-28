/* Copyright 2026 The JAX Authors.

Licensed under the Apache License, Version 2.0 (the "License");
you may not use this file except in compliance with the License.
You may obtain a copy of the License at

    http://www.apache.org/licenses/LICENSE-2.0

Unless required by applicable law or agreed to in writing, software
distributed under the License is distributed on an "AS IS" BASIS,
WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
See the License for the specific language governing permissions and
limitations under the License.
==============================================================================*/

#include "jaxlib/gpu/dynamic_library.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <filesystem>
#include <system_error>
#else
#include <dlfcn.h>
#endif

namespace jax {

DynamicLibrary::~DynamicLibrary() { Close(); }

bool DynamicLibrary::Open(const char* name) {
  Close();
#ifdef _WIN32
  process_ = name == nullptr;
  if (process_) {
    handle_ = GetModuleHandleW(nullptr);
  } else {
    std::filesystem::path path(name);
    DWORD search = LOAD_LIBRARY_SEARCH_DEFAULT_DIRS;
    if (path.has_parent_path()) {
      std::error_code error;
      path = std::filesystem::absolute(path, error);
      if (error) return false;
      search |= LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR;
    }
    handle_ = LoadLibraryExW(path.c_str(), nullptr, search);
  }
#else
  handle_ = dlopen(name, RTLD_LAZY);
#endif
  return handle_ != nullptr;
}

void* DynamicLibrary::Find(const char* symbol) const {
  if (handle_ == nullptr) return nullptr;
#ifdef _WIN32
  return reinterpret_cast<void*>(
      GetProcAddress(static_cast<HMODULE>(handle_), symbol));
#else
  return dlsym(handle_, symbol);
#endif
}

void DynamicLibrary::Close() noexcept {
  if (handle_ == nullptr) return;
#ifdef _WIN32
  if (!process_) FreeLibrary(static_cast<HMODULE>(handle_));
#else
  dlclose(handle_);
#endif
  handle_ = nullptr;
}

}  // namespace jax
