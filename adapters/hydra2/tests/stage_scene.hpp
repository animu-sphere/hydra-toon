// SPDX-License-Identifier: Apache-2.0
// A USD stage through UsdImaging into hdToon's delegate, synced into a
// FrameSnapshot: the scene of the measurement host and the Kumihimo host.
// Test and example code only.
#pragma once

#include "adapter.hpp"
#include "camera.hpp"

#include <pxr/imaging/hd/renderIndex.h>
#include <pxr/imaging/hd/rprimCollection.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/metrics.h>
#include <pxr/usd/usdGeom/tokens.h>
#include <pxr/usdImaging/usdImaging/sceneIndices.h>
#include <pxr/usdImaging/usdImaging/stageSceneIndex.h>

#include <memory>
#include <stdexcept>

namespace toon_stage {

// The stage through UsdImaging into hdToon's delegate, at its start time
// code or the default time; SetTime moves it and the next Sync reads it.
struct Scene {
  PXR_NS::HdToonRenderDelegate delegate;
  PXR_NS::UsdImagingSceneIndices indices;
  std::unique_ptr<PXR_NS::HdRenderIndex> index;
  Toon::viewport::UpAxis up = Toon::viewport::UpAxis::Y;
  // The stage's authored time range, when it has one.
  bool animated = false;
  double start = 0;
  double end = 0;
  double codes_per_second = 24;

  explicit Scene(const PXR_NS::UsdStageRefPtr& stage) {
    using namespace PXR_NS;
    UsdImagingCreateSceneIndicesInfo info;
    info.stage = stage;
    indices = UsdImagingCreateSceneIndices(info);
    index.reset(HdRenderIndex::New(&delegate, {}));
    if (index == nullptr) throw std::runtime_error("could not create the Hydra render index");
    index->InsertSceneIndex(indices.finalSceneIndex, SdfPath::AbsoluteRootPath());
    animated = stage->HasAuthoredTimeCodeRange();
    start = stage->GetStartTimeCode();
    end = stage->GetEndTimeCode();
    codes_per_second = stage->GetTimeCodesPerSecond();
    if (animated) {
      SetTime(start);
    } else {
      indices.stageSceneIndex->SetTime(UsdTimeCode::Default());
    }
    up = UsdGeomGetStageUpAxis(stage) == UsdGeomTokens->z
             ? Toon::viewport::UpAxis::Z
             : Toon::viewport::UpAxis::Y;
  }
  ~Scene() { index.reset(); }
  Scene(const Scene&) = delete;
  Scene& operator=(const Scene&) = delete;

  // The time code the next Sync evaluates, and the evaluation time in
  // seconds the delegate reads, as the native viewport sets them.
  void SetTime(double time) {
    using namespace PXR_NS;
    indices.stageSceneIndex->SetTime(UsdTimeCode(time));
    delegate.SetRenderSetting(TfToken("toon:timeSeconds"), VtValue(time / codes_per_second));
  }

  Toon::FrameSnapshot Sync() {
    using namespace PXR_NS;
    indices.stageSceneIndex->ApplyPendingUpdates();
    index->EnqueueCollectionToSync(HdRprimCollection(HdTokens->geometry,
        HdReprSelector(HdReprTokens->smoothHull)));
    HdTaskSharedPtrVector tasks;
    HdTaskContext context;
    index->SyncAll(&tasks, &context);
    return delegate.CommitScene();
  }
};

} // namespace toon_stage
