#include "detail.hpp"

#include <windows.h>
#include <shobjidl.h>
#include <shlobj.h>
#include <wrl.h>

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

namespace chupa::plugins::detail {
namespace {

using Microsoft::WRL::ComPtr;

std::wstring utf8_to_wide(std::string_view value) {
  if (value.empty()) {
    return {};
  }
  const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                                         static_cast<int>(value.size()), nullptr, 0);
  if (length <= 0) {
    return {};
  }
  std::wstring result(static_cast<std::size_t>(length), L'\0');
  MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                      static_cast<int>(value.size()), result.data(), length);
  return result;
}

std::string wide_to_utf8(std::wstring_view value) {
  if (value.empty()) {
    return {};
  }
  const int length = WideCharToMultiByte(CP_UTF8, 0, value.data(),
                                         static_cast<int>(value.size()), nullptr, 0,
                                         nullptr, nullptr);
  if (length <= 0) {
    return {};
  }
  std::string result(static_cast<std::size_t>(length), '\0');
  WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                      result.data(), length, nullptr, nullptr);
  return result;
}

std::wstring join_patterns(const std::vector<std::string>& patterns) {
  std::wstring result;
  for (const std::string& pattern : patterns) {
    if (!result.empty()) {
      result.push_back(L';');
    }
    result += utf8_to_wide(pattern);
  }
  return result;
}

std::optional<std::string> result_path(IFileDialog* dialog) {
  ComPtr<IShellItem> item;
  if (FAILED(dialog->GetResult(item.GetAddressOf())) || !item) {
    return std::nullopt;
  }
  PWSTR raw_path = nullptr;
  if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &raw_path)) || raw_path == nullptr) {
    return std::nullopt;
  }
  std::wstring path(raw_path);
  CoTaskMemFree(raw_path);
  return wide_to_utf8(path);
}

}  // namespace

std::optional<std::string> show_dialog(DialogKind kind,
                                       const DialogOptions& options) {
  const HRESULT com_result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  const bool should_uninitialize = SUCCEEDED(com_result);
  if (FAILED(com_result) && com_result != RPC_E_CHANGED_MODE) {
    return std::nullopt;
  }

  const CLSID& clsid = kind == DialogKind::save_file ? CLSID_FileSaveDialog
                                                      : CLSID_FileOpenDialog;
  ComPtr<IFileDialog> dialog;
  if (FAILED(CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(dialog.GetAddressOf()))) ||
      !dialog) {
    if (should_uninitialize) {
      CoUninitialize();
    }
    return std::nullopt;
  }

  FILEOPENDIALOGOPTIONS flags = FOS_FORCEFILESYSTEM;
  if (kind == DialogKind::open_folder) {
    flags |= FOS_PICKFOLDERS | FOS_PATHMUSTEXIST;
  } else if (kind == DialogKind::open_file) {
    flags |= FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST;
  } else {
    flags |= FOS_OVERWRITEPROMPT;
  }
  dialog->SetOptions(flags);

  const wchar_t* fallback_title = kind == DialogKind::save_file
                                      ? L"Save File"
                                      : (kind == DialogKind::open_folder ? L"Select Folder"
                                                                         : L"Open File");
  dialog->SetTitle(options.title.empty() ? fallback_title
                                         : utf8_to_wide(options.title).c_str());

  if (!options.default_path.empty()) {
    if (kind == DialogKind::save_file) {
      dialog->SetFileName(utf8_to_wide(options.default_path).c_str());
    } else if (kind == DialogKind::open_file) {
      dialog->SetFileName(utf8_to_wide(options.default_path).c_str());
    } else {
      ComPtr<IShellItem> folder;
      if (SUCCEEDED(SHCreateItemFromParsingName(
              utf8_to_wide(options.default_path).c_str(), nullptr,
              IID_PPV_ARGS(folder.GetAddressOf()))) &&
          folder) {
        dialog->SetFolder(folder.Get());
      }
    }
  }

  std::vector<std::wstring> filter_names;
  std::vector<std::wstring> filter_patterns;
  std::vector<COMDLG_FILTERSPEC> filters;
  filter_names.reserve(options.filters.size());
  filter_patterns.reserve(options.filters.size());
  filters.reserve(options.filters.size());
  for (const DialogFilter& filter : options.filters) {
    filter_names.push_back(filter.name.empty() ? L"Files" : utf8_to_wide(filter.name));
    filter_patterns.push_back(join_patterns(filter.patterns));
  }
  for (std::size_t i = 0; i < filter_names.size(); ++i) {
    filters.push_back(COMDLG_FILTERSPEC{filter_names[i].c_str(),
                                        filter_patterns[i].c_str()});
  }
  if (!filters.empty()) {
    dialog->SetFileTypes(static_cast<UINT>(filters.size()), filters.data());
  }

  std::optional<std::string> result;
  if (SUCCEEDED(dialog->Show(nullptr))) {
    result = result_path(dialog.Get());
  }
  if (should_uninitialize) {
    CoUninitialize();
  }
  return result;
}

}  // namespace chupa::plugins::detail
