# Northfall sky

[Overcast Soil (Pure Sky)](https://polyhaven.com/a/overcast_soil_puresky) by Sergej Majboroda
(original panorama) and Jarod Guest (sky edits). Poly Haven distributes the image under
[CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/).
See the [Poly Haven asset license](https://polyhaven.com/license).

The 4096 × 1024 JPEG retains the upper hemisphere of the 8192 × 4096 tone-mapped JPEG.
It is intended for a visible sky background. It contains no HDR radiance values.
The top row is the zenith, the last row is the horizon, and the horizontal axis wraps.

To regenerate from the repository root in PowerShell with curl and FFmpeg 8.1.1, run

~~~powershell
New-Item -ItemType Directory -Force build/sky | Out-Null
curl.exe --location --fail --silent --show-error 'https://dl.polyhaven.org/file/ph-assets/HDRIs/extra/Tonemapped%20JPG/overcast_soil_puresky.jpg' -o build/sky/overcast_soil_puresky.jpg
ffmpeg -v error -i build/sky/overcast_soil_puresky.jpg -vf "crop=iw:ih/2:0:0,scale=4096:1024:flags=lanczos" -frames:v 1 -q:v 2 -pix_fmt yuvj444p -y examples/forest/assets/sky/overcast.jpg
~~~

| File | SHA-256 |
| --- | --- |
| overcast_soil_puresky.jpg | 3D0363F3F1784FA9739F3F253F8E8F75871D9D6D663A9291BB2F8D012A041E9B |
| overcast.jpg | 239548F92611513BAC227C94686CD779CCEE058C2A1B9A9F32E33BC6556EBA33 |
