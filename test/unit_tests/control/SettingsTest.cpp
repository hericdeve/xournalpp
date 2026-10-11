/*
 * Xournal++
 *
 * This file is part of the Xournal UnitTests
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#include <gtest/gtest.h>

#include "control/settings/Settings.h"

TEST(SettingsTest, testLoadDoesNotThrowForNonExistingFilePath) {
    Settings settings{"non-existing-file-path"};
    EXPECT_NO_THROW(settings.load());
}

// Rudimentary test for Settings save/load - very crude
TEST(SettingsTest, testReadWrite) {
    auto saveReloadTest = [&](const fs::path& dir) {
        std::cout << "Test saving in " << dir << std::endl;
        const fs::path outPath = dir / "xournalpp-test-units_Settings_testReadWrite.xml";
        if (fs::exists(outPath)) {
            std::cout << "Removing file (already exist): " << dir << std::endl;
            fs::remove(outPath);
        };

        Settings settings(outPath);
        settings.transactionStart();
        settings.setAudioDisabled(true);               // bool
        settings.setDefaultSaveName(u8"foo/bar€_%H");  // u8string
        settings.setPreferredLocale("es");             // string
        PageTemplateSettings tp;
        tp.parse("xoj/"
                 "template\ncopyLastPageSettings=false\ncopyLastPageSize=true\nsize=5.123x8.764\nbackgroundType="
                 "cµßtom\nbackgroundTypeConfig=m1=3,®ændomString=↓↓↓\nbackgroundColor=#abcdef\n");
        settings.setPageTemplateSettings(tp);                          // string
        settings.setDisplayDpi(123);                                   // int
        settings.setStabilizerDrag(3.1415);                            // double
        settings.setBackgroundColor(Color(123, 45, 67));               // Color
        settings.setColorPaletteSetting("foo/bar€_palette");           // path
        settings.setEraserVisibility(ERASER_VISIBILITY_HOVER);         // enum
        settings.setCanvasThemeMode(CANVAS_THEME_FOLLOW_SYSTEM);       // enum
        settings.setFloatingToolbarVisible(true);                      // bool
        settings.setFloatingToolbarHorizontal(true);                   // bool
        settings.setFloatingToolbarX(150);                             // int
        settings.setFloatingToolbarY(250);                             // int
        settings.setSidebarSelectedTab(2);                             // unsigned int
        settings.setFont(XojFont{"myfontname italic 34"});             // Font
        settings.latexSettings.editorFont = XojFont{"myfonttest 52"};  // Font
        settings.setPreloadPagesAfter(145);                            // unsigned int
        settings.transactionEnd();                                     // calls save()

        Settings loaded(outPath);
        loaded.load();

        // For each type, we test one that has been changed and one that should be default
        EXPECT_EQ(settings.isAudioDisabled(), loaded.isAudioDisabled());                                    // bool
        EXPECT_EQ(settings.isAutoloadPdfXoj(), loaded.isAutoloadPdfXoj());                                  // bool
        EXPECT_EQ(settings.getDefaultSaveName(), loaded.getDefaultSaveName());                              // u8string
        EXPECT_EQ(settings.getDefaultPdfExportName(), loaded.getDefaultPdfExportName());                    // u8string
        EXPECT_EQ(settings.getPreferredLocale(), loaded.getPreferredLocale());                              // string
        EXPECT_EQ(settings.getPageTemplateSettings(), loaded.getPageTemplateSettings());                    // string
        EXPECT_EQ(settings.getDisplayDpi(), loaded.getDisplayDpi());                                        // int
        EXPECT_EQ(settings.getAddHorizontalSpaceAmountLeft(), loaded.getAddHorizontalSpaceAmountLeft());    // int
        EXPECT_EQ(settings.getStabilizerDrag(), loaded.getStabilizerDrag());                                // double
        EXPECT_EQ(settings.getCursorHighlightBorderWidth(), loaded.getCursorHighlightBorderWidth());        // double
        EXPECT_EQ(settings.getBackgroundColor(), loaded.getBackgroundColor());                              // Color
        EXPECT_EQ(settings.getActiveSelectionColor(), loaded.getActiveSelectionColor());                    // Color
        EXPECT_EQ(settings.getColorPaletteSetting(), loaded.getColorPaletteSetting());                      // path
        EXPECT_EQ(settings.getLastOpenPath(), loaded.getLastOpenPath());                                    // path
        EXPECT_EQ(settings.getEraserVisibility(), loaded.getEraserVisibility());                            // enum
        EXPECT_EQ(settings.getActiveViewMode(), loaded.getActiveViewMode());                                // enum
        EXPECT_EQ(settings.getCanvasThemeMode(), loaded.getCanvasThemeMode());                              // enum
        EXPECT_EQ(loaded.getCanvasThemeMode(), CANVAS_THEME_FOLLOW_SYSTEM);                                  // enum
        EXPECT_EQ(settings.isFloatingToolbarVisible(), loaded.isFloatingToolbarVisible());                  // bool
        EXPECT_EQ(settings.isFloatingToolbarHorizontal(), loaded.isFloatingToolbarHorizontal());            // bool
        EXPECT_EQ(settings.getFloatingToolbarX(), loaded.getFloatingToolbarX());                            // int
        EXPECT_EQ(settings.getFloatingToolbarY(), loaded.getFloatingToolbarY());                            // int
        EXPECT_EQ(settings.getDrawAndHoldEnabled(), loaded.getDrawAndHoldEnabled());                        // bool
        EXPECT_EQ(settings.getDrawAndHoldTimeout(), loaded.getDrawAndHoldTimeout());                        // int
        EXPECT_EQ(settings.getDrawAndHoldResizeEnabled(), loaded.getDrawAndHoldResizeEnabled());            // bool
        EXPECT_EQ(settings.getSidebarSelectedTab(), loaded.getSidebarSelectedTab());                        // unsigned int
        EXPECT_EQ(settings.getFont().getName(), loaded.getFont().getName());                                // Font
        EXPECT_EQ(settings.getFont().getSize(), loaded.getFont().getSize());                                // Font
        EXPECT_EQ(settings.latexSettings.editorFont.getName(), loaded.latexSettings.editorFont.getName());  // Font
        EXPECT_EQ(settings.latexSettings.editorFont.getSize(), loaded.latexSettings.editorFont.getSize());  // Font
        EXPECT_EQ(settings.getPreloadPagesAfter(), loaded.getPreloadPagesAfter());    // unsigned int
        EXPECT_EQ(settings.getPreloadPagesBefore(), loaded.getPreloadPagesBefore());  // unsigned int

        fs::remove(outPath);
    };
    saveReloadTest(fs::temp_directory_path());
}

TEST(SettingsTest, testCanvasThemeModeSerialization) {
    EXPECT_STREQ(canvasThemeModeToString(CANVAS_THEME_FOLLOW_SYSTEM), "followSystem");
    EXPECT_STREQ(canvasThemeModeToString(CANVAS_THEME_CUSTOM_COLORS), "customColors");
    EXPECT_STREQ(canvasThemeModeToString(CANVAS_THEME_DO_NOT_FOLLOW), "doNotFollow");

    EXPECT_EQ(canvasThemeModeFromString("followSystem"), CANVAS_THEME_FOLLOW_SYSTEM);
    EXPECT_EQ(canvasThemeModeFromString("customColors"), CANVAS_THEME_CUSTOM_COLORS);
    EXPECT_EQ(canvasThemeModeFromString("doNotFollow"), CANVAS_THEME_DO_NOT_FOLLOW);
    EXPECT_EQ(canvasThemeModeFromString("invalid"), CANVAS_THEME_DO_NOT_FOLLOW);
}

TEST(SettingsTest, testPageTemplateSettingsDefaultCopyLastPageSize) {
    PageTemplateSettings pts;
    EXPECT_TRUE(pts.isCopyLastPageSize());
    EXPECT_TRUE(pts.isCopyLastPageSettings());

    Settings settings{"non-existing-file-path"};
    EXPECT_TRUE(settings.getPageTemplateSettings().isCopyLastPageSize());
    EXPECT_TRUE(settings.getPageTemplateSettings().isCopyLastPageSettings());
}

TEST(SettingsTest, testFloatingToolbarSettingsDefaults) {
    Settings settings{"non-existing-file-path"};
    EXPECT_FALSE(settings.isFloatingToolbarVisible());
    EXPECT_FALSE(settings.isFloatingToolbarHorizontal());
    EXPECT_EQ(settings.getFloatingToolbarX(), 80);
    EXPECT_EQ(settings.getFloatingToolbarY(), 80);

    settings.setFloatingToolbarVisible(true);
    settings.setFloatingToolbarHorizontal(true);
    settings.setFloatingToolbarX(200);
    settings.setFloatingToolbarY(350);

    EXPECT_TRUE(settings.isFloatingToolbarVisible());
    EXPECT_TRUE(settings.isFloatingToolbarHorizontal());
    EXPECT_EQ(settings.getFloatingToolbarX(), 200);
    EXPECT_EQ(settings.getFloatingToolbarY(), 350);
}

TEST(SettingsTest, testDrawAndHoldSettingsDefaultsAndPersistence) {
    Settings settings{"non-existing-file-path"};
    EXPECT_TRUE(settings.getDrawAndHoldEnabled());
    EXPECT_EQ(settings.getDrawAndHoldTimeout(), 450);
    EXPECT_TRUE(settings.getDrawAndHoldResizeEnabled());

    settings.setDrawAndHoldEnabled(false);
    settings.setDrawAndHoldTimeout(600);
    settings.setDrawAndHoldResizeEnabled(false);

    EXPECT_FALSE(settings.getDrawAndHoldEnabled());
    EXPECT_EQ(settings.getDrawAndHoldTimeout(), 600);
    EXPECT_FALSE(settings.getDrawAndHoldResizeEnabled());
}

TEST(SettingsTest, testPenPresetsDefaultsAndPersistence) {
    Settings settings{"non-existing-file-path"};
    const auto& presets = settings.getPenPresets();
    ASSERT_GE(presets.size(), 4UL);
    EXPECT_EQ(presets[0].name, "Black Pen");
    EXPECT_EQ(presets[0].toolType, TOOL_PEN);
    EXPECT_EQ(presets[0].size, TOOL_SIZE_FINE);
    EXPECT_EQ(presets[0].color, Color(0x000000));

    EXPECT_EQ(presets[1].name, "Blue Pen");
    EXPECT_EQ(presets[1].toolType, TOOL_PEN);
    EXPECT_EQ(presets[1].color, Color(0x0055ff));

    // Custom preset list
    std::vector<PenPreset> customPresets;
    customPresets.emplace_back("custom_1", "Green Drafting Pen", TOOL_PEN, TOOL_SIZE_VERY_FINE, Color(0x00aa00));
    customPresets.emplace_back("custom_2", "Neon Pink Highlighter", TOOL_HIGHLIGHTER, TOOL_SIZE_THICK, Color(0xff0088));
    settings.setPenPresets(customPresets);

    EXPECT_EQ(settings.getPenPresets().size(), 2UL);
    EXPECT_EQ(settings.getPenPresets()[0].name, "Green Drafting Pen");
    EXPECT_EQ(settings.getPenPresets()[0].size, TOOL_SIZE_VERY_FINE);
    EXPECT_EQ(settings.getPenPresets()[0].color, Color(0x00aa00));
    EXPECT_EQ(settings.getPenPresets()[1].name, "Neon Pink Highlighter");
    EXPECT_EQ(settings.getPenPresets()[1].toolType, TOOL_HIGHLIGHTER);
    EXPECT_EQ(settings.getPenPresets()[1].size, TOOL_SIZE_THICK);
    EXPECT_EQ(settings.getPenPresets()[1].color, Color(0xff0088));

    // Save and reload test
    auto outPath = fs::temp_directory_path() / "xopp_preset_settings_test.xml";
    Settings settingsToSave{outPath};
    settingsToSave.setPenPresets(customPresets);
    settingsToSave.save();

    Settings loaded{outPath};
    loaded.load();
    ASSERT_EQ(loaded.getPenPresets().size(), 2UL);
    EXPECT_EQ(loaded.getPenPresets()[0].name, "Green Drafting Pen");
    EXPECT_EQ(loaded.getPenPresets()[0].size, TOOL_SIZE_VERY_FINE);
    EXPECT_EQ(loaded.getPenPresets()[0].color, Color(0x00aa00));
    EXPECT_EQ(loaded.getPenPresets()[1].name, "Neon Pink Highlighter");
    EXPECT_EQ(loaded.getPenPresets()[1].toolType, TOOL_HIGHLIGHTER);
    EXPECT_EQ(loaded.getPenPresets()[1].size, TOOL_SIZE_THICK);
    EXPECT_EQ(loaded.getPenPresets()[1].color, Color(0xff0088));

    fs::remove(outPath);
}

TEST(SettingsTest, testSElementModificationTracking) {
    SElement elem;
    EXPECT_FALSE(elem.isModified());

    // Setting new values marks modified
    elem.setInt("int_val", 42);
    EXPECT_TRUE(elem.isModified());
    elem.clearModified();
    EXPECT_FALSE(elem.isModified());

    // Setting the same value does not mark modified
    elem.setInt("int_val", 42);
    EXPECT_FALSE(elem.isModified());

    // Setting a different value marks modified
    elem.setInt("int_val", 43);
    EXPECT_TRUE(elem.isModified());
    elem.clearModified();

    // Bool testing
    elem.setBool("bool_val", true);
    EXPECT_TRUE(elem.isModified());
    elem.clearModified();
    elem.setBool("bool_val", true);
    EXPECT_FALSE(elem.isModified());
    elem.setBool("bool_val", false);
    EXPECT_TRUE(elem.isModified());
    elem.clearModified();

    // String testing
    elem.setString("str_val", "hello");
    EXPECT_TRUE(elem.isModified());
    elem.clearModified();
    elem.setString("str_val", "hello");
    EXPECT_FALSE(elem.isModified());
    elem.setString("str_val", "world");
    EXPECT_TRUE(elem.isModified());
    elem.clearModified();

    // Double testing
    elem.setDouble("dbl_val", 3.14);
    EXPECT_TRUE(elem.isModified());
    elem.clearModified();
    elem.setDouble("dbl_val", 3.14);
    EXPECT_FALSE(elem.isModified());
    elem.setDouble("dbl_val", 2.71);
    EXPECT_TRUE(elem.isModified());
    elem.clearModified();

    // Hex int testing
    elem.setIntHex("hex_val", 0xff00);
    EXPECT_TRUE(elem.isModified());
    elem.clearModified();
    elem.setIntHex("hex_val", 0xff00);
    EXPECT_FALSE(elem.isModified());
    elem.setIntHex("hex_val", 0x00ff);
    EXPECT_TRUE(elem.isModified());
    elem.clearModified();

    // Child element modification bubbles up to parent
    SElement& child = elem.child("child_elem");
    EXPECT_FALSE(elem.isModified());
    child.setString("tool_name", "PEN");
    EXPECT_TRUE(child.isModified());
    EXPECT_TRUE(elem.isModified());
    elem.clearModified();
    EXPECT_FALSE(elem.isModified());
    EXPECT_FALSE(child.isModified());
}

TEST(SettingsTest, testMultiWindowSettingsPreservation) {
    const fs::path settingsPath = fs::temp_directory_path() / "xopp_multi_window_settings_test.xml";
    if (fs::exists(settingsPath)) {
        fs::remove(settingsPath);
    }

    // Setup initial settings file
    {
        Settings initialSettings{settingsPath};
        initialSettings.setMainWndSize(800, 600);
        initialSettings.setFloatingToolbarHorizontal(true);
        initialSettings.setDrawAndHoldResizeEnabled(false);
        SElement& tools = initialSettings.getCustomElement("tools");
        tools.setString("current", "PEN");
        SElement& pen = tools.child("PEN");
        pen.setIntHex("color", 0x000000);
        initialSettings.save();
    }

    // Window 1 and Window 2 both load settings into independent objects
    Settings win1{settingsPath};
    win1.load();
    Settings win2{settingsPath};
    win2.load();

    EXPECT_FALSE(win1.hasCustomDataModifications());
    EXPECT_FALSE(win2.hasCustomDataModifications());

    // Window 1 modifies a setting and saves
    win1.setFloatingToolbarHorizontal(false);
    win1.setDrawAndHoldResizeEnabled(true);
    win1.save();

    // Window 2 closes without layout changes or tool modifications
    // Simulates Control::saveSettings() in Window 2:
    win2.setMainWndSize(800, 600);           // Same as win2's mainWndWidth/Height -> early return
    win2.setMainWndMaximized(false);        // Same -> early return
    win2.setMenubarVisible(true);           // Same -> early return
    win2.setToolbarVisible(true);           // Same -> early return
    win2.setSidebarVisible(true);           // Same -> early return
    win2.setFloatingToolbarVisible(false);  // Same -> early return

    // ToolHandler::saveSettings() in Window 2: same values as loaded
    SElement& win2Tools = win2.getCustomElement("tools");
    win2Tools.setString("current", "PEN");
    SElement& win2Pen = win2Tools.child("PEN");
    win2Pen.setIntHex("color", 0x000000);

    // Unmodified Window 2 has no custom data modifications
    EXPECT_FALSE(win2.hasCustomDataModifications());

    // Because hasCustomDataModifications() is false, Window 2 does NOT trigger a save
    if (win2.hasCustomDataModifications()) {
        win2.customSettingsChanged();
        win2.clearCustomDataModifications();
    }

    // Now open a new Window 3, loading the settings file:
    Settings win3{settingsPath};
    win3.load();

    // Verify Window 1's modifications were NOT overwritten by Window 2's closure
    EXPECT_EQ(win3.isFloatingToolbarHorizontal(), false);
    EXPECT_EQ(win3.getDrawAndHoldResizeEnabled(), true);

    fs::remove(settingsPath);
}
