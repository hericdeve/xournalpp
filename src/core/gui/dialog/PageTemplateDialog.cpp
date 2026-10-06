#include "PageTemplateDialog.h"

#include <cstdio>    // for sprintf
#include <ctime>     // for localtime, strftime, time
#include <fstream>   // for ofstream, basic_ostream
#include <memory>    // for allocator, unique_ptr
#include <optional>  // for optional
#include <string>    // for string, operator<<

#include <gdk/gdk.h>      // for GdkRGBA
#include <glib-object.h>  // for G_CALLBACK, g_signal_c...

#include "control/pagetype/PageTypeHandler.h"  // for PageTypeInfo, PageType...
#include "control/settings/Settings.h"         // for Settings
#include "control/Control.h"
#include "control/PageBackgroundChangeController.h"
#include "gui/Builder.h"                       // for Builder
#include "gui/MainWindow.h"
#include "gui/dialog/XojOpenDlg.h"             // for XojOpenDlg
#include "gui/menus/menubar/Menubar.h"
#include "gui/menus/menubar/PageTypeSubmenu.h"
#include "gui/menus/popoverMenus/PageTypeSelectionPopoverGridOnly.h"
#include "gui/toolbarMenubar/ToolMenuHandler.h"
#include "model/BackgroundConfig.h"
#include "model/Document.h"
#include "model/FormatDefinitions.h"  // for FormatUnits, XOJ_UNITS
#include "model/PageType.h"           // for PageType
#include "model/XojPage.h"            // for XojPage
#include "undo/PageBackgroundChangedUndoAction.h"
#include "undo/UndoRedoHandler.h"
#include "util/Color.h"               // for GdkRGBA_to_argb, rgb_t...
#include "util/PathUtil.h"            // for fromGFile, readString
#include "util/PopupWindowWrapper.h"  // for PopupWindowWrapper
#include "util/XojMsgBox.h"           // for XojMsgBox
#include "util/i18n.h"                // for _
#include "util/serdesstream.h"        // for serdes_stream

#include "FormatDialog.h"  // for FormatDialog
#include "filesystem.h"    // for path
#include <algorithm>

class GladeSearchpath;

constexpr auto UI_FILE = "pageTemplate.glade";
constexpr auto UI_DIALOG_NAME = "templateDialog";

using namespace xoj::popup;

struct SpacingUnit {
    const char* name;
    double scale;
};

static const SpacingUnit SPACING_UNITS[] = {
        {"mm", 72.0 / 25.4},
        {"cm", 72.0 / 2.54},
        {"in", 72.0},
        {"pt", 1.0},
};
static const int SPACING_UNIT_COUNT = sizeof(SPACING_UNITS) / sizeof(SpacingUnit);

PageTemplateDialog::PageTemplateDialog(GladeSearchpath* gladeSearchPath, Settings* settings, ToolMenuHandler* toolmenu,
                                       PageTypeHandler* types, Control* control):
        gladeSearchPath(gladeSearchPath), settings(settings), toolMenuHandler(toolmenu), types(types), control(control) {
    model = settings->getPageTemplateSettings();

    Builder builder(gladeSearchPath, UI_FILE);
    window.reset(GTK_WINDOW(builder.get(UI_DIALOG_NAME)));

    // Needs to be initialized after this->window
    pageTypeSelectionMenu = std::make_unique<PageTypeSelectionPopoverGridOnly>(types, settings, this);
    gtk_menu_button_set_popup(GTK_MENU_BUTTON(builder.get("btBackgroundDropdown")),
                              pageTypeSelectionMenu->getPopover());

    pageSizeLabel = GTK_LABEL(builder.get("lbPageSize"));
    backgroundTypeLabel = GTK_LABEL(builder.get("lbBackgroundType"));
    backgroundColorChooser = GTK_COLOR_CHOOSER(builder.get("cbBackgroundButton"));
    copyLastPageButton = GTK_TOGGLE_BUTTON(builder.get("cbCopyLastPage"));
    copyLastPageSizeButton = GTK_TOGGLE_BUTTON(builder.get("cbCopyLastPageSize"));

    patternSpacingLabel = GTK_LABEL(builder.get("lbPatternSpacing"));
    patternSpacingBox = GTK_WIDGET(builder.get("boxPatternSpacing"));
    patternSpacingSpin = GTK_SPIN_BUTTON(builder.get("spPatternSpacing"));
    patternSpacingUnit = GTK_COMBO_BOX_TEXT(builder.get("cbPatternSpacingUnit"));
    applyToCurrentPageButton = GTK_TOGGLE_BUTTON(builder.get("cbApplyToCurrentPage"));

    if (patternSpacingUnit) {
        for (int i = 0; i < SPACING_UNIT_COUNT; ++i) {
            gtk_combo_box_text_append_text(patternSpacingUnit, SPACING_UNITS[i].name);
        }
        int defaultUnitIdx = 0;  // "mm"
        if (settings->getSizeUnitIndex() == 1) {
            defaultUnitIdx = 2;  // "in"
        } else if (settings->getSizeUnitIndex() == 2) {
            defaultUnitIdx = 3;  // "pt"
        }
        gtk_combo_box_set_active(GTK_COMBO_BOX(patternSpacingUnit), defaultUnitIdx);
        currentSpacingScale = SPACING_UNITS[defaultUnitIdx].scale;

        g_signal_connect_swapped(patternSpacingUnit, "changed", G_CALLBACK(+[](PageTemplateDialog* self) {
            int active = gtk_combo_box_get_active(GTK_COMBO_BOX(self->patternSpacingUnit));
            if (active < 0 || active >= SPACING_UNIT_COUNT) {
                return;
            }
            double oldScale = self->currentSpacingScale;
            double newScale = SPACING_UNITS[active].scale;
            if (oldScale == newScale) {
                return;
            }
            double curVal = gtk_spin_button_get_value(self->patternSpacingSpin);
            double ptVal = curVal * oldScale;
            self->currentSpacingScale = newScale;
            gtk_spin_button_set_value(self->patternSpacingSpin, ptVal / newScale);
        }), this);
    }

    if (applyToCurrentPageButton) {
        if (control && control->getCurrentPage() && !control->getCurrentPage()->getBackgroundType().isPdfPage()) {
            gtk_widget_set_visible(GTK_WIDGET(applyToCurrentPageButton), TRUE);
        } else {
            gtk_widget_set_visible(GTK_WIDGET(applyToCurrentPageButton), FALSE);
        }
    }

    g_signal_connect_swapped(builder.get("btChangePaperSize"), "clicked",
                             G_CALLBACK(+[](PageTemplateDialog* self) { self->showPageSizeDialog(); }), this);

    g_signal_connect_swapped(builder.get("btLoad"), "clicked",
                             G_CALLBACK(+[](PageTemplateDialog* self) { self->loadFromFile(); }), this);

    g_signal_connect_swapped(builder.get("btSave"), "clicked",
                             G_CALLBACK(+[](PageTemplateDialog* self) { self->saveToFile(); }), this);

    g_signal_connect_swapped(builder.get("btCancel"), "clicked", G_CALLBACK(gtk_window_close), this->getWindow());
    g_signal_connect_swapped(builder.get("btOk"), "clicked", G_CALLBACK(+[](PageTemplateDialog* self) {
                                 self->saveToModel();
                                 self->settings->setPageTemplateSettings(self->model);
                                 self->toolMenuHandler->setDefaultNewPageType(self->model.getPageInsertType());
                                 self->toolMenuHandler->setDefaultNewPaperSize(
                                         self->model.isCopyLastPageSize() ? std::nullopt :
                                                                            std::optional(PaperSize(self->model)));
                                 if (self->control && self->applyToCurrentPageButton &&
                                     gtk_toggle_button_get_active(self->applyToCurrentPageButton)) {
                                     self->applyToCurrentPage();
                                 }
                                 self->saved = true;
                                 gtk_window_close(self->getWindow());
                             }),
                             this);

    updateDataFromModel();
}

PageTemplateDialog::~PageTemplateDialog() = default;

void PageTemplateDialog::updateDataFromModel() {
    GdkRGBA color = Util::rgb_to_GdkRGBA(model.getBackgroundColor());
    gtk_color_chooser_set_rgba(backgroundColorChooser, &color);

    updatePageSize();

    pageTypeSelectionMenu->setSelectedPT(model.getBackgroundType());

    const PageTypeInfo* info = types->getInfoOn(model.getBackgroundType());
    if (info) {
        gtk_label_set_text(backgroundTypeLabel, info->name.c_str());
    } else {
        std::string name = PageTypeHandler::getStringForPageTypeFormat(model.getBackgroundType().format);
        gtk_label_set_text(backgroundTypeLabel, name.c_str());
    }

    updateSpacingControls();

    gtk_toggle_button_set_active(copyLastPageButton, model.isCopyLastPageSettings());
    gtk_toggle_button_set_active(copyLastPageSizeButton, model.isCopyLastPageSize());
}

void PageTemplateDialog::changeCurrentPageBackground(const PageTypeInfo* info) {
    if (!info) {
        return;
    }
    model.setBackgroundType(info->page);

    gtk_label_set_text(backgroundTypeLabel, info->name.c_str());

    updateSpacingControls();
}

void PageTemplateDialog::updateSpacingControls() {
    if (!patternSpacingLabel || !patternSpacingBox || !patternSpacingSpin) {
        return;
    }

    PageTypeFormat fmt = model.getBackgroundType().format;
    bool isPattern = (fmt == PageTypeFormat::Dotted || fmt == PageTypeFormat::IsoDotted ||
                      fmt == PageTypeFormat::Graph || fmt == PageTypeFormat::IsoGraph ||
                      fmt == PageTypeFormat::Ruled || fmt == PageTypeFormat::Lined);

    if (!isPattern) {
        gtk_widget_set_visible(GTK_WIDGET(patternSpacingLabel), FALSE);
        gtk_widget_set_visible(patternSpacingBox, FALSE);
        return;
    }

    gtk_widget_set_visible(GTK_WIDGET(patternSpacingLabel), TRUE);
    gtk_widget_set_visible(patternSpacingBox, TRUE);

    if (fmt == PageTypeFormat::Dotted || fmt == PageTypeFormat::IsoDotted) {
        gtk_label_set_markup(patternSpacingLabel, _("<b>Dot Spacing</b>"));
    } else if (fmt == PageTypeFormat::Graph || fmt == PageTypeFormat::IsoGraph) {
        gtk_label_set_markup(patternSpacingLabel, _("<b>Grid Spacing</b>"));
    } else {
        gtk_label_set_markup(patternSpacingLabel, _("<b>Line Spacing</b>"));
    }

    BackgroundConfig config(model.getBackgroundType().config);
    double rasterPt = 0.0;
    if (!config.loadValue(background_config_strings::CFG_RASTER, rasterPt) || rasterPt <= 0.0) {
        if (fmt == PageTypeFormat::Ruled || fmt == PageTypeFormat::Lined) {
            rasterPt = 24.0;
        } else {
            rasterPt = 14.173228346;  // 5mm
        }
    }

    double displayVal = rasterPt / currentSpacingScale;
    gtk_spin_button_set_value(patternSpacingSpin, displayVal);
}

void PageTemplateDialog::saveToModel() {
    model.setCopyLastPageSettings(gtk_toggle_button_get_active(copyLastPageButton));
    model.setCopyLastPageSize(gtk_toggle_button_get_active(copyLastPageSizeButton));

    GdkRGBA color;
    gtk_color_chooser_get_rgba(backgroundColorChooser, &color);
    model.setBackgroundColor(Util::GdkRGBA_to_argb(color));

    PageTypeFormat fmt = model.getBackgroundType().format;
    bool isPattern = (fmt == PageTypeFormat::Dotted || fmt == PageTypeFormat::IsoDotted ||
                      fmt == PageTypeFormat::Graph || fmt == PageTypeFormat::IsoGraph ||
                      fmt == PageTypeFormat::Ruled || fmt == PageTypeFormat::Lined);
    if (isPattern && patternSpacingSpin) {
        double val = gtk_spin_button_get_value(patternSpacingSpin);
        double rasterPt = std::clamp(val * currentSpacingScale, 0.5, 2000.0);
        BackgroundConfig cfg(model.getBackgroundType().config);
        cfg.setValue(background_config_strings::CFG_RASTER, rasterPt);
        PageType pt = model.getBackgroundType();
        pt.config = cfg.toString();
        model.setBackgroundType(pt);
    }
}

void PageTemplateDialog::applyToCurrentPage() {
    if (!control) {
        return;
    }
    auto page = control->getCurrentPage();
    if (!page || page->getBackgroundType().isPdfPage()) {
        return;
    }
    size_t pageNr = control->getCurrentPageNo();
    if (pageNr == npos) {
        return;
    }

    Document* doc = control->getDocument();
    doc->lock();
    double origW = page->getWidth();
    double origH = page->getHeight();
    BackgroundImage origImg = page->getBackgroundImage();
    size_t origPdfPage = page->getPdfPageNr();
    PageType origType = page->getBackgroundType();

    page->setBackgroundType(model.getBackgroundType());
    page->setBackgroundColor(model.getBackgroundColor());
    doc->unlock();

    control->getUndoRedoHandler()->addUndoAction(
            std::make_unique<PageBackgroundChangedUndoAction>(page, origType, origPdfPage, origImg, origW, origH));
    control->firePageChanged(pageNr);
    control->updateBackgroundSizeButton();
    if (control->getWindow() && control->getWindow()->getMenubar()) {
        control->getWindow()->getMenubar()->getPageTypeSubmenu().setSelectedPT(model.getBackgroundType());
    }
}

void PageTemplateDialog::saveToFile() {
    saveToModel();

    GtkWidget* dialog =
            gtk_file_chooser_dialog_new(_("Save File"), this->getWindow(), GTK_FILE_CHOOSER_ACTION_SAVE, _("_Cancel"),
                                        GTK_RESPONSE_CANCEL, _("_Save"), GTK_RESPONSE_OK, nullptr);

    GtkFileFilter* filterXoj = gtk_file_filter_new();
    gtk_file_filter_set_name(filterXoj, _("Xournal++ template"));
    gtk_file_filter_add_mime_type(filterXoj, "application/x-xopt");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), filterXoj);

    if (!settings->getLastSavePath().empty()) {
        gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(dialog), Util::toGFile(settings->getLastSavePath()).get(),
                                            nullptr);
    }

    time_t curtime = time(nullptr);
    char stime[128];
    strftime(stime, sizeof(stime), "%F-Template-%H-%M.xopt", localtime(&curtime));
    fs::path saveFilename = stime;  // There may be an issue here, if the C and C++ locales do not use the same encoding

    gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(dialog), Util::toGFilename(saveFilename).c_str());

    class FileDlg final {
    public:
        FileDlg(GtkDialog* dialog, PageTemplateDialog* parent): window(GTK_WINDOW(dialog)), parent(parent) {
            this->signalId = g_signal_connect(
                    dialog, "response", G_CALLBACK((+[](GtkDialog* dialog, int response, gpointer data) {
                        FileDlg* self = static_cast<FileDlg*>(data);
                        if (response == GTK_RESPONSE_OK) {
                            auto file = Util::fromGFile(
                                    xoj::util::GObjectSPtr<GFile>(gtk_file_chooser_get_file(GTK_FILE_CHOOSER(dialog)),
                                                                  xoj::util::adopt)
                                            .get());

                            auto saveTemplate = [self, dialog](const fs::path& file) {
                                // Closing the window causes another "response" signal, which we want to ignore
                                g_signal_handler_disconnect(dialog, self->signalId);
                                gtk_window_close(GTK_WINDOW(dialog));
                                self->parent->settings->setLastSavePath(file.parent_path());

                                auto out = serdes_stream<std::ofstream>(file);
                                out << self->parent->model.toString();
                            };
                            XojMsgBox::replaceFileQuestion(GTK_WINDOW(dialog), std::move(file),
                                                           std::move(saveTemplate));
                        } else {
                            // Closing the window causes another "response" signal, which we want to ignore
                            g_signal_handler_disconnect(dialog, self->signalId);
                            gtk_window_close(GTK_WINDOW(dialog));  // Deletes self, don't do anything after this
                        }
                    })),
                    this);
        }
        ~FileDlg() = default;

        inline GtkWindow* getWindow() const { return window.get(); }

    private:
        xoj::util::GtkWindowUPtr window;
        PageTemplateDialog* parent;
        gulong signalId;
    };

    auto popup = xoj::popup::PopupWindowWrapper<FileDlg>(GTK_DIALOG(dialog), this);
    popup.show(GTK_WINDOW(this->getWindow()));
}

void PageTemplateDialog::loadFromFile() {
    xoj::OpenDlg::showOpenTemplateDialog(this->getWindow(), settings, [this](fs::path path) {
        auto contents = Util::readString(path);
        if (!contents.has_value()) {
            return;
        }
        model.parse(*contents);

        updateDataFromModel();
    });
}

void PageTemplateDialog::updatePageSize() {
    const FormatUnits* formatUnit = &XOJ_UNITS[settings->getSizeUnitIndex()];

    char buffer[64];
    sprintf(buffer, "%0.2lf", model.getPageWidth() / formatUnit->scale);
    std::string pageSize = buffer;
    pageSize += formatUnit->name;
    pageSize += " x ";

    sprintf(buffer, "%0.2lf", model.getPageHeight() / formatUnit->scale);
    pageSize += buffer;
    pageSize += formatUnit->name;

    gtk_label_set_text(pageSizeLabel, pageSize.c_str());
}

void PageTemplateDialog::showPageSizeDialog() {
    auto popup = xoj::popup::PopupWindowWrapper<xoj::popup::FormatDialog>(gladeSearchPath, settings,
                                                                          model.getPageWidth(), model.getPageHeight(),
                                                                          [dlg = this](double width, double height) {
                                                                              dlg->model.setPageWidth(width);
                                                                              dlg->model.setPageHeight(height);

                                                                              dlg->updatePageSize();
                                                                          });
    popup.show(this->getWindow());
}

/**
 * The dialog was confirmed / saved
 */
auto PageTemplateDialog::isSaved() const -> bool { return saved; }
