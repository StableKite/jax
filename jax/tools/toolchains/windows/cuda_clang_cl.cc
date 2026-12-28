// Copyright 2026 The JAX Authors.
// Licensed under the Apache License, Version 2.0.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <fcntl.h>
#include <io.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using Arguments = std::vector<std::wstring>;

std::wstring Wide(const std::string& value) {
  if (value.empty()) return {};
  int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                                 static_cast<int>(value.size()), nullptr, 0);
  if (size == 0) throw std::runtime_error("invalid UTF-8 argument file");
  std::wstring result(size, L'\0');
  MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                      static_cast<int>(value.size()), result.data(), size);
  return result;
}

std::filesystem::path ExtendedPath(const std::filesystem::path& input) {
  if (input.native().starts_with(L"\\\\?\\")) return input;
  auto absolute = std::filesystem::absolute(input).lexically_normal().make_preferred();
  const auto& name = absolute.native();
  if (name.starts_with(L"\\\\")) return L"\\\\?\\UNC\\" + name.substr(2);
  return L"\\\\?\\" + name;
}

Arguments Expand(const Arguments& input) {
  Arguments result;
  for (const auto& arg : input) {
    if (!arg.starts_with(L'@')) {
      result.push_back(arg);
      continue;
    }
    std::ifstream response(ExtendedPath(arg.substr(1)), std::ios::binary);
    if (!response) throw std::runtime_error("unable to open compiler response file");
    std::string contents((std::istreambuf_iterator<char>(response)), {});
    for (char& ch : contents) {
      if (ch == '\r' || ch == '\n') ch = ' ';
    }
    int count = 0;
    auto parsed = CommandLineToArgvW((L"compiler " + Wide(contents)).c_str(), &count);
    if (!parsed) throw std::runtime_error("unable to read compiler response arguments");
    for (int i = 1; i < count; ++i) result.emplace_back(parsed[i]);
    LocalFree(parsed);
  }
  return result;
}

std::wstring Quote(const std::wstring& argument) {
  std::wstring quoted = L"\"";
  size_t pending = 0;
  for (wchar_t ch : argument) {
    if (ch == L'\\') {
      ++pending;
      continue;
    }
    quoted.append(ch == L'"' ? 2 * pending + 1 : pending, L'\\');
    pending = 0;
    quoted += ch;
  }
  return quoted.append(2 * pending, L'\\') + L'"';
}

bool IsNvccIntermediateInclude(const std::string& line) {
  const std::string prefix = "Note: including file:";
  if (!line.starts_with(prefix)) return false;
  const auto begin = line.find_first_not_of(" \t", prefix.size());
  if (begin == std::string::npos) return false;
  const auto end = line.find_last_not_of("\r\n");
  const std::filesystem::path path(line.substr(begin, end - begin + 1));
  const auto name = path.filename().native();
  if (!name.starts_with(L"tmpxft_") ||
      !(name.ends_with(L".fatbin.c") || name.ends_with(L".cudafe1.stub.c"))) {
    return false;
  }
  wchar_t directory[32768];
  const auto size = GetTempPathW(32768, directory);
  if (size == 0 || size >= 32768) return false;
  std::error_code error;
  // NVCC can print the long directory name when Bazel supplied the 8.3 alias.
  return std::filesystem::equivalent(directory, path.parent_path(), error) && !error;
}

void ForwardCudaOutput(HANDLE handle) {
  _setmode(_fileno(stdout), _O_BINARY);
  std::string text;
  char block[4096];
  DWORD count;
  while (ReadFile(handle, block, sizeof(block), &count, nullptr) && count != 0) {
    text.append(block, count);
    size_t start = 0;
    for (size_t newline; (newline = text.find('\n', start)) != std::string::npos; start = newline + 1) {
      const auto line = text.substr(start, newline - start + 1);
      if (!IsNvccIntermediateInclude(line)) std::cout << line;
    }
    text.erase(0, start);
  }
  if (!IsNvccIntermediateInclude(text)) std::cout << text;
}

int Run(const std::wstring& executable, const Arguments& args, bool cuda = false) {
  std::wstring command = Quote(executable);
  for (const auto& arg : args) command += L" " + Quote(arg);
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION process{};
  HANDLE read_pipe = nullptr;
  HANDLE write_pipe = nullptr;
  if (cuda) {
    SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
    if (!CreatePipe(&read_pipe, &write_pipe, &security, 0)) {
      throw std::runtime_error("unable to capture NVCC dependency output");
    }
    if (!SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0)) {
      CloseHandle(read_pipe);
      CloseHandle(write_pipe);
      throw std::runtime_error("unable to configure NVCC output pipe");
    }
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = write_pipe;
    startup.hStdError = write_pipe;
  }
  const auto started = CreateProcessW(executable.c_str(), command.data(), nullptr,
                                      nullptr, TRUE, 0, nullptr, nullptr, &startup, &process);
  const auto error = GetLastError();
  if (write_pipe) CloseHandle(write_pipe);
  if (!started) {
    if (read_pipe) CloseHandle(read_pipe);
    throw std::runtime_error("unable to start compiler: " + std::to_string(error));
  }
  if (read_pipe) {
    ForwardCudaOutput(read_pipe);
    CloseHandle(read_pipe);
  }
  CloseHandle(process.hThread);
  DWORD status = 1;
  if (WaitForSingleObject(process.hProcess, INFINITE) == WAIT_OBJECT_0) {
    GetExitCodeProcess(process.hProcess, &status);
  }
  CloseHandle(process.hProcess);
  return static_cast<int>(status);
}

bool CompilesCuda(const Arguments& args) {
  for (size_t i = 1; i < args.size(); ++i) {
    if (args[i - 1] == L"-x" && args[i] == L"cuda") return true;
  }
  return false;
}

Arguments NvccArguments(const Arguments& input, const std::wstring& host) {
  // Bazel already selected the host toolset and populated its include paths.
  Arguments result{L"--compiler-bindir", host, L"--use-local-env", L"-x", L"cu"};
  std::wstring standard;
  for (size_t i = 0; i < input.size(); ++i) {
    const auto& arg = input[i];
    if (arg == L"-x" && i + 1 < input.size() && input[i + 1] == L"cuda") {
      ++i;
    } else if (arg.starts_with(L"/std:")) {
      standard = L"--std=" + arg.substr(5);
    } else if (arg == L"/DCLANG_CUDA=1" || arg == L"-DCLANG_CUDA=1" ||
               arg == L"-Werror=mismatched-tags" || arg == L"--no-cuda-include-ptx=all" ||
               arg.starts_with(L"--cuda-feature=+ptx")) {
      // These switches describe Clang's CUDA front end and PTX selection.
    } else if (arg.starts_with(L"--cuda-gpu-arch=sm_")) {
      const auto architecture = arg.substr(std::wstring(L"--cuda-gpu-arch=sm_").size());
      result.push_back(L"--generate-code=arch=compute_" + architecture + L",code=sm_" + architecture);
    } else if (arg.starts_with(L"--cuda-include-ptx=sm_")) {
      const auto architecture = arg.substr(std::wstring(L"--cuda-include-ptx=sm_").size());
      result.push_back(L"--generate-code=arch=compute_" + architecture + L",code=compute_" + architecture);
    } else if (arg == L"-Xcuda-fatbinary=--compress-all") {
      result.push_back(L"--compress-mode=size");
    } else if (arg == L"-Wno-unused-result") {
      result.push_back(L"-Xcompiler=/wd4834");
    } else if (arg == L"-Wno-ctad-maybe-unsupported" || arg == L"-Wno-self-move" ||
               arg == L"-Wno-pragma-once-outside-header") {
      // These warning groups have no MSVC diagnostic.
    } else if (arg == L"-fexceptions") {
      result.push_back(L"-Xcompiler=/EHsc");
    } else if (arg.starts_with(L"-nvcc_options=")) {
      result.push_back(L"--" + arg.substr(std::wstring(L"-nvcc_options=").size()));
    } else if (arg.starts_with(L"/Fo")) {
      result.push_back(L"-o");
      result.push_back(arg.substr(3));
    } else if (arg.starts_with(L"/D") || arg.starts_with(L"/I") || arg == L"/c") {
      result.push_back(L"-" + arg.substr(1));
    } else if (arg.starts_with(L'/')) {
      result.push_back(L"-Xcompiler=" + arg);
    } else {
      result.push_back(arg);
    }
  }
  if (!standard.empty()) result.push_back(standard);
  return result;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  try {
    wchar_t image[32768];
    const DWORD length = GetModuleFileNameW(nullptr, image, 32768);
    if (length == 0 || length == 32768) throw std::runtime_error("compiler launcher path is unavailable");
    std::ifstream config(std::filesystem::path(image).parent_path() / "cuda-clang-cl.paths");
    std::string clang, nvcc, host, resources;
    if (!std::getline(config, clang) || !std::getline(config, nvcc) || !std::getline(config, host) ||
        !std::getline(config, resources)) {
      throw std::runtime_error("cuda-clang-cl.paths must contain clang-cl, NVCC, the MSVC bin and Clang resources");
    }
    Arguments original(argv + 1, argv + argc);
    const auto expanded = Expand(original);
    if (!CompilesCuda(expanded)) {
      // Bazel lists the LLVM overlay as a built-in include directory.
      original.push_back(L"-resource-dir=" + Wide(resources));
      return Run(Wide(clang), original);
    }
    return Run(Wide(nvcc), NvccArguments(expanded, Wide(host)), true);
  } catch (const std::exception& error) {
    std::cerr << "Windows CUDA compiler launcher: " << error.what() << '\n';
    return 1;
  }
}
