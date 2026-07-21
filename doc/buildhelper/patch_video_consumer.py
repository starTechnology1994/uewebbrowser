#!/usr/bin/env python3
import sys

target = '/work/cefbuild/chromium/src/cef/libcef/browser/osr/video_consumer_osr.cc'

with open(target, 'r') as f:
    content = f.read()

old = """void CefVideoConsumerOSR::SizeChanged(const gfx::Size& size_in_pixels) {
  if (size_in_pixels_ == size_in_pixels) {
    return;
  }
  size_in_pixels_ = size_in_pixels;

  // Capture resolution will be held constant.
  video_capturer_->SetResolutionConstraints(size_in_pixels, size_in_pixels,
                                            true /* use_fixed_aspect_ratio */);
}"""

new = """void CefVideoConsumerOSR::SizeChanged(const gfx::Size& size_in_pixels) {
  if (size_in_pixels_ == size_in_pixels) {
    return;
  }
  size_in_pixels_ = size_in_pixels;

  // Capture resolution will be held constant.
  video_capturer_->SetResolutionConstraints(size_in_pixels, size_in_pixels,
                                            true /* use_fixed_aspect_ratio */);

  // Restart capturer to force DMA-BUF buffer pool reallocation at the new
  // resolution.  SetResolutionConstraints() only updates the capture oracle;
  // the actual buffer pool is allocated during Start() and will not reflect
  // the new size until the capturer is restarted.
  video_capturer_->Stop();
  video_capturer_->Start(
      this, use_shared_texture_
                ? viz::mojom::BufferFormatPreference::kPreferGpuMemoryBuffer
                : viz::mojom::BufferFormatPreference::kDefault);
}"""

if old not in content:
    print("ERROR: old method not found in source!")
    sys.exit(1)

content = content.replace(old, new)

with open(target, 'w') as f:
    f.write(content)

print("SUCCESS: video_consumer_osr.cc patched (DMA-BUF resize restart)")

# Verify
with open(target, 'r') as f:
    verify = f.read()
if 'video_capturer_->Stop();' in verify:
    print("VERIFY: Stop() call confirmed in source")
