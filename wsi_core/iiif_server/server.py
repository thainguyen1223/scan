# server.py – Minimal FastAPI IIIF tile server

"""Simple IIIF Image API server for OME‑TIFF/SVS slides.

- Serves slide files from a directory (supports .ome.tiff, .svs, .tiff, .tif)
- Implements the `info.json` endpoint and the tile endpoint
  `/{{slide_id}}/{{region}}/{{size}}/{{rotation}}/{{quality}}.{{format}}`.
- Uses Pillow to read image dimensions and generate tiles on‑the‑fly.

Usage:
    uvicorn server:app --host 0.0.0.0 --port 8000

    Set SLIDES_DIR environment variable to specify slides directory:
    set SLIDES_DIR=C:\path\to\slides
    uvicorn server:app --host 0.0.0.0 --port 8000
"""

from fastapi import FastAPI, HTTPException
from fastapi.responses import JSONResponse, StreamingResponse, HTMLResponse
from fastapi.staticfiles import StaticFiles
from pathlib import Path
from typing import Tuple, Dict, Optional
import os
import io
import math
from PIL import Image

# Disable PIL decompression bomb protection for large WSI files
Image.MAX_IMAGE_PIXELS = None

# Try to import OpenSlide for better WSI support
try:
    import openslide
    HAS_OPENSLIDE = True
    print("OpenSlide available - using optimized WSI reading")
except ImportError:
    HAS_OPENSLIDE = False
    print("OpenSlide not found - using PIL (may be slower for large files)")

app = FastAPI(title="PathoCam IIIF Server")

# Slides directory - can be set via environment variable
SLIDES_DIR = Path(os.environ.get("SLIDES_DIR", Path(__file__).parent.parent / "test"))
TILE_SIZE = 256

# Supported file extensions
SUPPORTED_EXTENSIONS = {".ome.tiff", ".svs", ".tiff", ".tif", ".png", ".jpg", ".jpeg"}

# Cache for slide metadata and OpenSlide objects
slide_cache: Dict[str, dict] = {}
openslide_cache: Dict[str, "openslide.OpenSlide"] = {}  # Cache OpenSlide objects for performance

def get_openslide(slide_id: str, path: Path) -> "openslide.OpenSlide":
    """Get cached OpenSlide object or create new one"""
    if slide_id not in openslide_cache:
        openslide_cache[slide_id] = openslide.OpenSlide(str(path))
    return openslide_cache[slide_id]

def get_slide_path(slide_id: str) -> Optional[Path]:
    """Find slide file by ID (filename without extension)"""
    for ext in SUPPORTED_EXTENSIONS:
        path = SLIDES_DIR / f"{slide_id}{ext}"
        if path.exists():
            return path
    # Also check for exact filename match
    path = SLIDES_DIR / slide_id
    if path.exists():
        return path
    return None

def get_slide_info(slide_id: str) -> dict:
    """Get or cache slide metadata"""
    if slide_id in slide_cache:
        return slide_cache[slide_id]

    path = get_slide_path(slide_id)
    if not path:
        raise HTTPException(status_code=404, detail=f"Slide not found: {slide_id}")

    # Use OpenSlide for SVS files if available
    use_openslide = HAS_OPENSLIDE and path.suffix.lower() in {'.svs', '.tiff', '.tif', '.ndpi', '.vms', '.vmu', '.scn', '.mrxs', '.bif'}

    if use_openslide:
        try:
            slide = openslide.OpenSlide(str(path))
            width, height = slide.dimensions
            max_level = slide.level_count - 1
            slide.close()
        except Exception as e:
            print(f"OpenSlide failed for {path}, falling back to PIL: {e}")
            use_openslide = False

    if not use_openslide:
        with Image.open(path) as img:
            width, height = img.size
            max_level = int(math.log2(max(width, height)))

    info = {
        "path": path,
        "width": width,
        "height": height,
        "max_level": max_level,
        "use_openslide": use_openslide,
    }
    slide_cache[slide_id] = info
    return info

@app.get("/")
async def index():
    """List available slides and provide viewer links"""
    slides = []
    if SLIDES_DIR.exists():
        for ext in SUPPORTED_EXTENSIONS:
            for f in SLIDES_DIR.glob(f"*{ext}"):
                slide_id = f.stem
                if ext == ".ome.tiff":
                    slide_id = f.name.replace(".ome.tiff", "")
                slides.append({"id": slide_id, "file": f.name})

    html = """
    <!DOCTYPE html>
    <html>
    <head>
        <title>PathoCam IIIF Server</title>
        <style>
            body { font-family: Arial, sans-serif; margin: 40px; background: #1a1a2e; color: #eee; }
            h1 { color: #4CAF50; }
            .slide-list { list-style: none; padding: 0; }
            .slide-list li { margin: 10px 0; padding: 15px; background: #16213e; border-radius: 8px; }
            .slide-list a { color: #00d4ff; text-decoration: none; font-size: 18px; }
            .slide-list a:hover { text-decoration: underline; }
            .info { color: #888; margin-top: 20px; }
            code { background: #0f3460; padding: 2px 8px; border-radius: 4px; }
        </style>
    </head>
    <body>
        <h1>🔬 PathoCam IIIF Server</h1>
        <p>Slides directory: <code>""" + str(SLIDES_DIR) + """</code></p>
    """

    if slides:
        html += "<h2>Available Slides:</h2><ul class='slide-list'>"
        for s in slides:
            html += f'<li><a href="/viewer/{s["id"]}">{s["file"]}</a> - <a href="/{s["id"]}/info.json">[info.json]</a></li>'
        html += "</ul>"
    else:
        html += """
        <p class='info'>No slides found. Export a slide from PathoCam GUI using File → Export.</p>
        <p class='info'>Or set SLIDES_DIR environment variable to point to your slides folder.</p>
        """

    html += "</body></html>"
    return HTMLResponse(content=html)

@app.get("/viewer/{slide_id}")
async def viewer(slide_id: str):
    """OpenSeadragon viewer for a specific slide"""
    info = get_slide_info(slide_id)  # Verify slide exists

    html = f"""
    <!DOCTYPE html>
    <html lang="en">
    <head>
        <meta charset="UTF-8">
        <title>WSI Viewer – {slide_id}</title>
        <style>
            body, html {{ margin:0; padding:0; height:100%; overflow:hidden; }}
            #viewer {{ width:100%; height:100%; background:#000; }}
            #info {{ position: absolute; top: 10px; left: 10px; color: white; background: rgba(0,0,0,0.7);
                     padding: 10px; border-radius: 5px; font-family: Arial; }}
            #info a {{ color: #00d4ff; }}
        </style>
        <script src="https://cdnjs.cloudflare.com/ajax/libs/openseadragon/4.1.0/openseadragon.min.js"></script>
    </head>
    <body>
    <div id="viewer"></div>
    <div id="info">
        <a href="/">← Back to list</a> | {slide_id} ({info['width']}x{info['height']})
    </div>
    <script>
        const viewer = OpenSeadragon({{
            id: "viewer",
            prefixUrl: "https://cdnjs.cloudflare.com/ajax/libs/openseadragon/4.1.0/images/",
            tileSources: "/{slide_id}/info.json",
            showNavigator: true,
            defaultZoomLevel: 0,
            minZoomLevel: 0,
            maxZoomLevel: 10,
            visibilityRatio: 1.0,
            constrainDuringPan: true
        }});
    </script>
    </body>
    </html>
    """
    return HTMLResponse(content=html)

@app.get("/{slide_id}/info.json")
async def info(slide_id: str):
    """IIIF Image Information endpoint"""
    slide = get_slide_info(slide_id)

    info_data = {
        "@context": "http://iiif.io/api/image/3/context.json",
        "id": f"http://localhost:8000/{slide_id}",
        "type": "ImageService3",
        "width": slide["width"],
        "height": slide["height"],
        "profile": "level2",
        "protocol": "http://iiif.io/api/image",
        "tiles": [{"width": TILE_SIZE, "scaleFactors": [2 ** i for i in range(slide["max_level"] + 1)]}],
        "extraFeatures": ["sizeByWh", "regionByPx"],
    }
    return JSONResponse(content=info_data)

def parse_region(region: str, width: int, height: int) -> Tuple[int, int, int, int]:
    """Parse IIIF region parameter"""
    if region == "full":
        return 0, 0, width, height
    try:
        x, y, w, h = map(int, region.split(","))
        return x, y, w, h
    except Exception:
        raise HTTPException(status_code=400, detail="Invalid region format")

def parse_size(size: str, region_w: int, region_h: int) -> Tuple[int, int]:
    """Parse IIIF size parameter"""
    if size in {"full", "max"}:
        return region_w, region_h
    try:
        if size.startswith("^"):
            size = size[1:]  # Remove upscale prefix
        if "," in size:
            w, h = size.split(",")
            w = int(w) if w else int(region_w * int(h) / region_h)
            h = int(h) if h else int(region_h * int(w) / region_w)
            return w, h
        elif size.startswith("!"):
            # Best fit within w,h
            max_w, max_h = map(int, size[1:].split(","))
            scale = min(max_w / region_w, max_h / region_h)
            return int(region_w * scale), int(region_h * scale)
        else:
            # Just width, calculate height
            w = int(size)
            h = int(region_h * w / region_w)
            return w, h
    except Exception:
        raise HTTPException(status_code=400, detail="Invalid size format")

@app.get("/{slide_id}/{region}/{size}/{rotation}/{quality}.{format}")
async def tile(
    slide_id: str,
    region: str,
    size: str,
    rotation: str,
    quality: str,
    format: str,
):
    """IIIF Image tile endpoint"""
    if format.lower() not in {"png", "jpg", "jpeg"}:
        raise HTTPException(status_code=400, detail="Unsupported format")

    slide = get_slide_info(slide_id)
    x, y, w, h = parse_region(region, slide["width"], slide["height"])
    target_w, target_h = parse_size(size, w, h)

    # Use OpenSlide if available and supported
    if slide.get("use_openslide", False):
        osr = get_openslide(slide_id, slide["path"])  # Use cached OpenSlide object

        # Find the best level for the requested size
        downsample = w / target_w if target_w > 0 else 1
        level = osr.get_best_level_for_downsample(downsample)
        level_downsample = osr.level_downsamples[level]

        # Calculate coordinates at this level
        level_w = int(w / level_downsample)
        level_h = int(h / level_downsample)

        # Read region at optimal level
        region_img = osr.read_region((x, y), level, (level_w, level_h))
        region_img = region_img.convert("RGB")

        # Resize to exact target size if needed
        if region_img.size != (target_w, target_h):
            region_img = region_img.resize((target_w, target_h), Image.LANCZOS)
    else:
        # Fallback to PIL
        with Image.open(slide["path"]) as img:
            # Crop region
            region_img = img.crop((x, y, x + w, y + h))
            # Resize to requested size
            if (target_w, target_h) != (w, h):
                region_img = region_img.resize((target_w, target_h), Image.LANCZOS)
            # Convert to RGB if needed
            if region_img.mode in ('RGBA', 'P', 'LA'):
                region_img = region_img.convert('RGB')

    # Handle rotation
    if rotation and rotation != "0":
        try:
            angle = float(rotation.replace("!", ""))
            if angle != 0:
                region_img = region_img.rotate(-angle, expand=True)
        except ValueError:
            pass

    # Output to bytes
    buf = io.BytesIO()
    out_format = "JPEG" if format.lower() in {"jpg", "jpeg"} else "PNG"
    region_img.save(buf, format=out_format, quality=90 if out_format == "JPEG" else None)
    buf.seek(0)
    media_type = "image/jpeg" if out_format == "JPEG" else "image/png"
    return StreamingResponse(buf, media_type=media_type)

# To run: uvicorn server:app --host 0.0.0.0 --port 8000
