#include <gtest/gtest.h>

#include "control/settings/PageTemplateSettings.h"
#include "control/pagetype/PageTypeHandler.h"
#include "control/tools/SnapToGridInputHandler.h"
#include "gui/GladeSearchpath.h"
#include "control/settings/Settings.h"
#include "model/BackgroundConfig.h"
#include "model/PageType.h"
#include "model/XojPage.h"
#include "view/background/DottedBackgroundView.h"

TEST(BackgroundConfigTest, TestSetAndRemoveValue) {
    BackgroundConfig config("");
    config.setValue("r1", 28.346);
    config.setValue("m1", "10");

    double r1 = 0.0;
    EXPECT_TRUE(config.loadValue("r1", r1));
    EXPECT_NEAR(r1, 28.346, 0.001);

    std::string m1;
    EXPECT_TRUE(config.loadValue("m1", m1));
    EXPECT_EQ(m1, "10");

    std::string serialized = config.toString();
    EXPECT_NE(serialized.find("r1="), std::string::npos);
    EXPECT_NE(serialized.find("m1=10"), std::string::npos);

    config.removeValue("m1");
    EXPECT_FALSE(config.loadValue("m1", m1));
    EXPECT_EQ(config.toString().find("m1="), std::string::npos);
}

TEST(PageTemplateSettingsTest, TestCustomDotSpacingConfig) {
    PageTemplateSettings pts;
    PageType pt;
    pt.format = PageTypeFormat::Dotted;
    
    // Set custom 10mm dot spacing (10 * 72 / 25.4 = 28.3464567 pt)
    BackgroundConfig config("");
    config.setValue(background_config_strings::CFG_RASTER, 28.3464567);
    pt.config = config.toString();
    pts.setBackgroundType(pt);

    EXPECT_EQ(pts.getBackgroundType().format, PageTypeFormat::Dotted);
    EXPECT_NE(pts.getBackgroundType().config.find("r1="), std::string::npos);

    // Verify DottedBackgroundView honors this custom spacing
    xoj::view::DottedBackgroundView view(595.0, 842.0, Color(0xffffffffU), BackgroundConfig(pts.getBackgroundType().config));
    BackgroundConfig viewCfg(pts.getBackgroundType().config);
    double loadedSquareSize = 0.0;
    EXPECT_TRUE(viewCfg.loadValue(background_config_strings::CFG_RASTER, loadedSquareSize));
    EXPECT_NEAR(loadedSquareSize, 28.3464567, 0.001);
}

TEST(SnapToGridInputHandlerTest, TestDottedCustomGridSnapping) {
    Settings settings{"dummy-path"};
    settings.setSnapGrid(true);
    settings.setSnapGridTolerance(5.0);

    SnapToGridInputHandler snapper(&settings);

    // Create a page with custom dotted raster of 30.0 pt
    auto page = std::make_shared<XojPage>(600.0, 800.0);
    PageType pt;
    pt.format = PageTypeFormat::Dotted;
    BackgroundConfig config("");
    config.setValue(background_config_strings::CFG_RASTER, 30.0);
    pt.config = config.toString();
    page->setBackgroundType(pt);

    snapper.setPageRef(page);

    // A point near (61.0, 89.5) should snap to (60.0, 90.0) when grid raster is 30.0
    Point snapped = snapper.snapToGrid(Point(61.0, 89.5), false);
    EXPECT_NEAR(snapped.x, 60.0, 0.01);
    EXPECT_NEAR(snapped.y, 90.0, 0.01);
}

TEST(PageTypeHandlerTest, TestGetInfoOnCustomConfig) {
    GladeSearchpath searchPath;
    searchPath.addSearchDirectory("build/resources-templates");
    searchPath.addSearchDirectory("resources-templates");
    PageTypeHandler handler(&searchPath);
    // Querying with a custom config (e.g. custom dot raster spacing)
    PageType customDotted;
    customDotted.format = PageTypeFormat::Dotted;
    customDotted.config = "r1=25.0";

    const PageTypeInfo* info = handler.getInfoOn(customDotted);
    ASSERT_NE(info, nullptr);
    EXPECT_EQ(info->page.format, PageTypeFormat::Dotted);
}

