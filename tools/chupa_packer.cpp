#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct Options {
  fs::path input;
  fs::path output_cpp;
  fs::path output_hpp;
  std::string name_space = "chupa_assets";
};

void print_usage(std::ostream& out) {
  out << "Usage: chupa_packer --input <dir> --output-cpp <file> --output-hpp <file>\n"
         "                    [--namespace <ns>]\n";
}

bool valid_namespace(std::string_view value) {
  if (value.empty()) {
    return false;
  }

  bool segment_start = true;
  for (std::size_t i = 0; i < value.size(); ++i) {
    const char c = value[i];
    if (c == ':') {
      if (segment_start || i + 1 >= value.size() || value[i + 1] != ':') {
        return false;
      }
      ++i;
      segment_start = true;
      continue;
    }

    const auto byte = static_cast<unsigned char>(c);
    if (segment_start) {
      if (std::isalpha(byte) == 0 && c != '_') {
        return false;
      }
      segment_start = false;
    } else if (std::isalnum(byte) == 0 && c != '_') {
      return false;
    }
  }
  return !segment_start;
}

bool parse_options(int argc, char** argv, Options& options, std::string& error) {
  for (int i = 1; i < argc; ++i) {
    const std::string_view argument = argv[i];
    auto value = [&](std::string_view option) -> std::string_view {
      if (i + 1 >= argc) {
        error = "missing value for " + std::string(option);
        return {};
      }
      return argv[++i];
    };

    if (argument == "--input") {
      options.input = value(argument);
    } else if (argument == "--output-cpp") {
      options.output_cpp = value(argument);
    } else if (argument == "--output-hpp") {
      options.output_hpp = value(argument);
    } else if (argument == "--namespace") {
      options.name_space = std::string(value(argument));
    } else if (argument == "--help" || argument == "-h") {
      print_usage(std::cout);
      std::exit(0);
    } else {
      error = "unknown option: " + std::string(argument);
      return false;
    }

    if (!error.empty()) {
      return false;
    }
  }

  if (options.input.empty() || options.output_cpp.empty() || options.output_hpp.empty()) {
    error = "--input, --output-cpp and --output-hpp are required";
    return false;
  }
  if (!valid_namespace(options.name_space)) {
    error = "invalid C++ namespace: " + options.name_space;
    return false;
  }
  return true;
}

bool collect_files(const fs::path& root, std::vector<fs::path>& files, std::string& error) {
  std::error_code ec;
  if (!fs::is_directory(root, ec) || ec) {
    error = "not a directory: " + root.string();
    return false;
  }

  fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec);
  const fs::recursive_directory_iterator end;
  if (ec) {
    error = "cannot scan " + root.string() + ": " + ec.message();
    return false;
  }

  for (; it != end; it.increment(ec)) {
    if (ec) {
      error = "cannot scan " + root.string() + ": " + ec.message();
      return false;
    }

    std::error_code status_error;
    if (it->is_regular_file(status_error)) {
      files.push_back(it->path());
    } else if (status_error) {
      error = "cannot inspect " + it->path().string() + ": " + status_error.message();
      return false;
    }
  }

  if (ec) {
    error = "cannot scan " + root.string() + ": " + ec.message();
    return false;
  }

  std::sort(files.begin(), files.end());
  return true;
}

bool read_file(const fs::path& path, std::vector<std::uint8_t>& data, std::string& error) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    error = "cannot open " + path.string();
    return false;
  }

  data.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  if (input.bad()) {
    error = "cannot read " + path.string();
    return false;
  }
  return true;
}

std::string cpp_string(std::string_view value) {
  std::string out;
  out.reserve(value.size() + 2);
  out.push_back('"');
  for (const unsigned char c : value) {
    switch (c) {
      case '\\':
        out += "\\\\";
        break;
      case '"':
        out += "\\\"";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if (c >= 0x20 && c < 0x7f) {
          out.push_back(static_cast<char>(c));
        } else {
          out.push_back('\\');
          out.push_back(static_cast<char>('0' + ((c >> 6) & 7)));
          out.push_back(static_cast<char>('0' + ((c >> 3) & 7)));
          out.push_back(static_cast<char>('0' + (c & 7)));
        }
        break;
    }
  }
  out.push_back('"');
  return out;
}

bool ensure_parent(const fs::path& path, std::string& error) {
  const fs::path parent = path.parent_path();
  if (parent.empty()) {
    return true;
  }
  std::error_code ec;
  fs::create_directories(parent, ec);
  if (ec) {
    error = "cannot create " + parent.string() + ": " + ec.message();
    return false;
  }
  return true;
}

bool write_header(const Options& options, std::string& error) {
  if (!ensure_parent(options.output_hpp, error)) {
    return false;
  }

  std::ofstream out(options.output_hpp, std::ios::binary);
  if (!out) {
    error = "cannot open " + options.output_hpp.string();
    return false;
  }

  out << "// Generated by chupa_packer. Do not edit.\n"
      << "#pragma once\n\n"
      << "#include <chupa/assets.hpp>\n\n"
      << "namespace " << options.name_space << " {\n\n"
      << "chupa::AssetBundle make_assets();\n\n"
      << "}  // namespace " << options.name_space << "\n";

  if (!out) {
    error = "cannot write " + options.output_hpp.string();
    return false;
  }
  return true;
}

bool write_source(const Options& options, const std::vector<fs::path>& files,
                  const std::vector<std::vector<std::uint8_t>>& contents, std::string& error) {
  if (!ensure_parent(options.output_cpp, error)) {
    return false;
  }

  std::ofstream out(options.output_cpp, std::ios::binary);
  if (!out) {
    error = "cannot open " + options.output_cpp.string();
    return false;
  }

  constexpr char kHex[] = "0123456789abcdef";

  out << "// Generated by chupa_packer. Do not edit.\n"
      << "#include " << cpp_string(options.output_hpp.filename().string()) << "\n\n"
      << "#include <chupa/assets.hpp>\n"
      << "#include <cstdint>\n"
      << "#include <span>\n\n"
      << "namespace " << options.name_space << " {\n"
      << "namespace {\n\n";

  for (std::size_t i = 0; i < files.size(); ++i) {
    const auto& data = contents[i];
    if (data.empty()) {
      out << "const std::uint8_t asset_" << i << "[1] = {0};\n";
      continue;
    }

    out << "const std::uint8_t asset_" << i << "[] = {\n";
    for (std::size_t j = 0; j < data.size(); ++j) {
      if (j % 12 == 0) {
        out << "  ";
      }
      out << "0x" << kHex[data[j] >> 4] << kHex[data[j] & 0x0f];
      if (j + 1 != data.size()) {
        out << ", ";
      }
      if (j % 12 == 11 || j + 1 == data.size()) {
        out << '\n';
      }
    }
    out << "};\n";
  }

  out << "}  // namespace\n\n"
      << "chupa::AssetBundle make_assets() {\n"
      << "  chupa::AssetBundle bundle;\n";

  for (std::size_t i = 0; i < files.size(); ++i) {
    std::error_code ec;
    const fs::path relative = fs::relative(files[i], options.input, ec);
    if (ec) {
      error = "cannot make " + files[i].string() + " relative: " + ec.message();
      return false;
    }

    const std::string url = "/" + relative.generic_string();
    const std::string size = contents[i].empty() ? "0" : "sizeof(asset_" + std::to_string(i) + ")";
    out << "  bundle.add(" << cpp_string(url) << ", std::span<const std::uint8_t>(asset_" << i
        << ", " << size << "));\n";
  }

  out << "  return bundle;\n"
      << "}\n\n"
      << "}  // namespace " << options.name_space << "\n";

  if (!out) {
    error = "cannot write " + options.output_cpp.string();
    return false;
  }
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  Options options;
  std::string error;
  if (!parse_options(argc, argv, options, error)) {
    std::cerr << "chupa_packer: " << error << "\n";
    print_usage(std::cerr);
    return 1;
  }

  std::vector<fs::path> files;
  if (!collect_files(options.input, files, error)) {
    std::cerr << "chupa_packer: " << error << "\n";
    return 1;
  }

  std::vector<std::vector<std::uint8_t>> contents;
  contents.reserve(files.size());
  for (const auto& file : files) {
    std::vector<std::uint8_t> data;
    if (!read_file(file, data, error)) {
      std::cerr << "chupa_packer: " << error << "\n";
      return 1;
    }
    contents.push_back(std::move(data));
  }

  if (!write_header(options, error) || !write_source(options, files, contents, error)) {
    std::cerr << "chupa_packer: " << error << "\n";
    return 1;
  }

  std::cout << "chupa_packer: embedded " << files.size() << " asset(s) from " << options.input
            << "\n";
  return 0;
}
