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

#ifndef JAXLIB_GPU_DYNAMIC_LIBRARY_H_
#define JAXLIB_GPU_DYNAMIC_LIBRARY_H_

namespace jax {

class DynamicLibrary {
 public:
  DynamicLibrary() = default;
  ~DynamicLibrary();
  DynamicLibrary(const DynamicLibrary&) = delete;
  DynamicLibrary& operator=(const DynamicLibrary&) = delete;

  bool Open(const char* name);
  void* Find(const char* symbol) const;

 private:
  void Close() noexcept;

  void* handle_ = nullptr;
#ifdef _WIN32
  bool process_ = false;
#endif
};

}  // namespace jax

#endif  // JAXLIB_GPU_DYNAMIC_LIBRARY_H_
