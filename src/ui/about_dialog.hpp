#pragma once

#include "ui/layout.hpp"

#include <string>

class wxStaticText;

namespace fatty {

class AboutDialog : public PositionedDialog {
 public:
  AboutDialog(wxWindow* parent, const std::string& version);

 private:
  void on_version_click();
  void open_catalog();

  wxStaticText* version_line_{};
  wxStaticText* reveal_{};
  int clicks_ = 0;
  bool revealed_ = false;
  std::string version_;
};

class QuirkCatalogDialog : public PositionedDialog {
 public:
  explicit QuirkCatalogDialog(wxWindow* parent);
};

void show_about_dialog(wxWindow* parent, const std::string& version);
void show_quirk_catalog(wxWindow* parent);

}  // namespace fatty
