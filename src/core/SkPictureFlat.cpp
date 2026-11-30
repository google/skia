/*
 * Copyright 2011 Google Inc.
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "src/core/SkPictureFlat.h"

#include "include/core/SkTypeface.h"

///////////////////////////////////////////////////////////////////////////////

void SkTypefacePlayback::setCount(size_t count) { fArray.reset(count); }
