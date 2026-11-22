// File › Render Image's sizes: the presets, the view's in the frame's shape, a side typed, a file's name
#include "app/picture_sizes.hpp"

#include <gtest/gtest.h>

#include <iterator>

using namespace fv::app;

TEST(PictureSizes, TheViewsSizeTakesTheFramesShapeKeepingItsLargerSide) {
  // no frame: the view's own
  EXPECT_EQ(framedSize({1600, 900}, 0.0f), QSize(1600, 900));
  // a square frame in a wide view: as wide as the view was
  EXPECT_EQ(framedSize({1600, 900}, 1.0f), QSize(1600, 1600));
  // a portrait frame: its height the view's larger side
  EXPECT_EQ(framedSize({1600, 900}, 2.0f / 3.0f), QSize(1067, 1600));
  // the view's own shape: the view's own size
  EXPECT_EQ(framedSize({1920, 1080}, 16.0f / 9.0f), QSize(1920, 1080));
}

TEST(PictureSizes, APresetIsFoundByItsSizeAndTheViewsByItself) {
  EXPECT_EQ(presetOf({999, 999}, true), 0u);  // the view's, whatever its size
  const auto fullHd = presetOf({1920, 1080}, false);
  ASSERT_TRUE(fullHd);
  EXPECT_EQ(kSizePresets[*fullHd].width, 1920u);
  EXPECT_FALSE(presetOf({1921, 1080}, false));  // the old app's Custom
  EXPECT_TRUE(kSizePresets[0].view());
  // the old app's nine, the poster last
  ASSERT_EQ(std::size(kSizePresets), 9u);
  EXPECT_EQ(kSizePresets[8].width, 3000u);
  EXPECT_EQ(kSizePresets[8].height, 4500u);
}

TEST(PictureSizes, ASideTypedWithTheShapeLockedMovesTheOther) {
  EXPECT_EQ(withWidth({1920, 1080}, 3840, true), QSize(3840, 2160));
  EXPECT_EQ(withWidth({1920, 1080}, 3840, false), QSize(3840, 1080));
  EXPECT_EQ(withHeight({1920, 1080}, 540, true), QSize(960, 540));
  EXPECT_EQ(withHeight({1920, 1080}, 540, false), QSize(1920, 540));
  // below the smallest side a side is taken as it
  EXPECT_EQ(withWidth({1920, 1080}, 4, false), QSize(16, 1080));
  EXPECT_EQ(withWidth({160, 90}, 16, true), QSize(16, 16));  // the other kept at the smallest too
  // what isn't a width leaves it as it was
  EXPECT_EQ(withWidth({1920, 1080}, 0, true), QSize(1920, 1080));
  EXPECT_EQ(withHeight({1920, 1080}, -3, true), QSize(1920, 1080));
}

TEST(PictureSizes, AFileIsNamedForWhatItShowsItsSizeAndWhenItWasMade) {
  const QDateTime when(QDate(2026, 11, 22), QTime(9, 5, 7));
  EXPECT_EQ(pictureFileName(QStringLiteral("Leyla 9.fvscene"), {3840, 2160}, when, QStringLiteral("png")),
            QStringLiteral("Leyla 9-3840x2160-2026-11-22-09-05-07.png"));
  // what a file's name can't hold, replaced
  EXPECT_EQ(pictureFileName(QStringLiteral("a/b:c"), {16, 16}, when, QStringLiteral("exr")),
            QStringLiteral("a_b_c-16x16-2026-11-22-09-05-07.exr"));
  EXPECT_EQ(pictureFileName(QString(), {1280, 720}, when, QStringLiteral("jpg")),
            QStringLiteral("render-1280x720-2026-11-22-09-05-07.jpg"));
}
