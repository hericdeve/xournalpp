/*
 * Xournal++
 *
 * Dialog to configure page template for new pages
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <memory>  // for unique_ptr

#include "control/settings/PageTemplateSettings.h"  // for PageTemplateSettings
#include "util/raii/GtkWindowUPtr.h"

class PageTypeHandler;
class PageTypeInfo;
class GladeSearchpath;
class Settings;
class ToolMenuHandler;
class PageTypeSelectionPopoverGridOnly;
class Control;

namespace xoj::popup {
class PageTemplateDialog final {
public:
    PageTemplateDialog(GladeSearchpath* gladeSearchPath, Settings* settings, ToolMenuHandler* toolmenu,
                       PageTypeHandler* types, Control* control = nullptr);
    PageTemplateDialog(PageTemplateDialog&) = delete;
    PageTemplateDialog(PageTemplateDialog&&) = delete;
    PageTemplateDialog& operator=(PageTemplateDialog&) = delete;
    PageTemplateDialog&& operator=(PageTemplateDialog&&) = delete;
    ~PageTemplateDialog();

public:
    /**
     * The dialog was confirmed / saved
     */
    bool isSaved() const;

    void changeCurrentPageBackground(const PageTypeInfo* info);

    inline GtkWindow* getWindow() const { return window.get(); }

private:
    void showPageSizeDialog();
    void updatePageSize();
    void saveToFile();
    void loadFromFile();
    void updateDataFromModel();
    void saveToModel();
    void updateSpacingControls();
    void applyToCurrentPage();

private:
    GladeSearchpath* gladeSearchPath;  // For opening subdialogs as needed
    xoj::util::GtkWindowUPtr window;

    Settings* settings;
    ToolMenuHandler* toolMenuHandler;
    PageTypeHandler* types;
    Control* control;

    PageTemplateSettings model;

    std::unique_ptr<PageTypeSelectionPopoverGridOnly> pageTypeSelectionMenu;

    /**
     * The dialog was confirmed / saved
     */
    bool saved = false;

    double currentSpacingScale = 2.83464567;  // Points per unit (default: mm)

private:
    // Sub-widgets, owned by this->window
    GtkLabel* pageSizeLabel;
    GtkLabel* backgroundTypeLabel;
    GtkColorChooser* backgroundColorChooser;
    GtkToggleButton* copyLastPageButton;
    GtkToggleButton* copyLastPageSizeButton;

    GtkLabel* patternSpacingLabel = nullptr;
    GtkWidget* patternSpacingBox = nullptr;
    GtkSpinButton* patternSpacingSpin = nullptr;
    GtkComboBoxText* patternSpacingUnit = nullptr;
    GtkToggleButton* applyToCurrentPageButton = nullptr;
};
};  // namespace xoj::popup
