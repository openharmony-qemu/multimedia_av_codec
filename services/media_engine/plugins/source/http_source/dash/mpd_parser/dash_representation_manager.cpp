/*
 * Copyright (c) 2024-2024 Huawei Device Co., Ltd.
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "dash_representation_manager.h"
#include "dash_manager_util.h"

namespace OHOS {
namespace Media {
namespace Plugins {
namespace HttpPlugin {
DashRepresentationManager::DashRepresentationManager(DashRepresentationInfo *rep)
{
    SetRepresentationInfo(rep);
}

DashRepresentationManager::~DashRepresentationManager()
{
    // 析构时 shared_ptr 引用计数已归零，保证无并发访问者，无需加锁
    Clear();
    while (!retiredInitSegments_.empty()) {
        DashUrlType *retiredInitSegment = retiredInitSegments_.front();
        retiredInitSegments_.pop_front();
        delete retiredInitSegment;
    }
}

void DashRepresentationManager::Reset()
{
    std::lock_guard<std::mutex> lock(mutex_);
    this->representationInfo_ = nullptr;
    this->previousRepresentationInfo_ = nullptr;
    Clear();
}

void DashRepresentationManager::SetRepresentationInfo(DashRepresentationInfo *rep)
{
    std::lock_guard<std::mutex> lock(mutex_);
    representationInfo_ = rep;
    // if representationInfo changed, update it
    if (previousRepresentationInfo_ == nullptr || previousRepresentationInfo_ != rep) {
        Init();
        previousRepresentationInfo_ = rep;
    }
}

void DashRepresentationManager::Init()
{
    if (this->representationInfo_ == nullptr) {
        return;
    }

    // before init, clear initSegment
    Clear();

    // ----------  init initial segment -------------------
    ParseInitSegment();
}

void DashRepresentationManager::Clear()
{
    // Defer the free of initSegment_: any pointer already handed out by GetInitSegment() must stay
    // valid until the manager is destroyed. Retired segments are released in the destructor.
    if (initSegment_ != nullptr) {
        retiredInitSegments_.push_back(initSegment_);
        initSegment_ = nullptr;
    }

    this->segTmpltFlag_ = 0;
}

void DashRepresentationManager::ParseInitSegment()
{
    if (representationInfo_->representationSegBase_ && representationInfo_->representationSegBase_->initialization_) {
        delete initSegment_;
        initSegment_ = nullptr;
        initSegment_ = CloneUrlType(representationInfo_->representationSegBase_->initialization_);
    } else if (representationInfo_->representationSegList_ &&
               representationInfo_->representationSegList_->multSegBaseInfo_.segBaseInfo_.initialization_) {
        delete initSegment_;
        initSegment_ = nullptr;
        initSegment_ =
            CloneUrlType(representationInfo_->representationSegList_->multSegBaseInfo_.segBaseInfo_.initialization_);
    } else if (representationInfo_->representationSegTmplt_) {
        ParseInitSegmentBySegTmplt();
    } else if (initSegment_ != nullptr) {
        delete initSegment_;
        initSegment_ = nullptr;
    }

    // if sourceUrl is not present, use BaseURL, use BaseURL in mpd
}

void DashRepresentationManager::ParseInitSegmentBySegTmplt()
{
    if (representationInfo_->representationSegTmplt_->multSegBaseInfo_.segBaseInfo_.initialization_) {
        delete initSegment_;
        initSegment_ = nullptr;
        initSegment_ =
            CloneUrlType(representationInfo_->representationSegTmplt_->multSegBaseInfo_.segBaseInfo_.initialization_);
    } else if (representationInfo_->representationSegTmplt_->segTmpltInitialization_.length() > 0) {
        delete initSegment_;
        initSegment_ = nullptr;
        initSegment_ = new DashUrlType;
        if (initSegment_ != nullptr) {
            initSegment_->sourceUrl_ = representationInfo_->representationSegTmplt_->segTmpltInitialization_;
            this->segTmpltFlag_ = 1;
        }
    } else if (initSegment_ != nullptr) {
        delete initSegment_;
        initSegment_ = nullptr;
    }
}

DashUrlType *DashRepresentationManager::GetInitSegment(int32_t &flag)
{
    std::lock_guard<std::mutex> lock(mutex_);
    flag = this->segTmpltFlag_;
    // The returned pointer stays valid until the manager is destroyed (replaced init segments are
    // only freed in the destructor), so the caller may safely use it after unlocking.
    return this->initSegment_;
}

DashRepresentationInfo *DashRepresentationManager::GetRepresentationInfo()
{
    std::lock_guard<std::mutex> lock(mutex_);
    return this->representationInfo_;
}

DashRepresentationInfo *DashRepresentationManager::GetPreviousRepresentationInfo()
{
    std::lock_guard<std::mutex> lock(mutex_);
    return this->previousRepresentationInfo_;
}
} // namespace HttpPluginLite
} // namespace Plugin
} // namespace Media
} // namespace OHOS
