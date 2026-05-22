#!/usr/bin/env python3
import sys
from pathlib import Path
import json
import os
import re
import shutil

# Usage: python generate_landingmed_metadata.py <scan_folder>
# It reads Scan.txt and Images/ and creates Blocks/L00/ links, BlocksJson.json and main metadata JSON.


def parse_scan_txt(path: Path):
    data = {}
    current_section = None
    with path.open('r', encoding='utf-8', errors='ignore') as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith('#'):
                continue
            m = re.match(r"\[(.+)\]", line)
            if m:
                current_section = m.group(1)
                data[current_section] = {}
                continue
            if '=' in line and current_section is not None:
                k, v = line.split('=', 1)
                data[current_section][k.strip()] = v.strip()
    return data


def pad(num, width):
    return str(num).zfill(width)


def main(folder):
    folder = Path(folder)
    if not folder.exists():
        print('Folder not found:', folder)
        return 1
    scan_txt = folder / 'Scan.txt'
    if not scan_txt.exists():
        print('Scan.txt not found in', folder)
        return 1
    parsed = parse_scan_txt(scan_txt)
    general = parsed.get('General', {})
    images_section = parsed.get('Images', {})

    rows = int(general.get('RowCount', '0'))
    cols = int(general.get('ColumnCount', '0'))
    image_width = int(general.get('ImageWidth', general.get('FieldWidth', '1024')))
    image_height = int(general.get('ImageHeight', '1024'))
    image_file_template = general.get('ImageFileName', 'IMG%1x%2.jpg')
    index_width = int(general.get('ImageIndexWidth', '3'))
    index_first = int(general.get('ImageIndexFirst', '1'))

    images_dir = folder / general.get('ImagesPath', 'Images')
    if not images_dir.exists():
        print('Images directory not found:', images_dir)
        return 1

    # list available files
    files = sorted([p.name for p in images_dir.iterdir() if p.is_file()])

    # Build mapping from keys RowxxxColxxx in Images section if available
    # The Scan.txt encodes Row001x001 and Col001x001 etc.
    coords = {}
    rowcol_keys = [k for k in images_section.keys()]
    # Collect pairs
    for k, v in images_section.items():
        m = re.match(r'Row(\d{3})x(\d{3})', k)
        if m:
            r = int(m.group(1))
            c = int(m.group(2))
            y = int(v)
            # find corresponding Col key
            colkey = f'Col{m.group(1)}x{m.group(2)}'
            x = int(images_section.get(colkey, '0'))
            coords[(r, c)] = (x, y)

    # prepare Blocks folder
    blocks_folder = folder / 'Blocks' / 'L00'
    blocks_folder.parent.mkdir(parents=True, exist_ok=True)
    blocks_folder.mkdir(parents=True, exist_ok=True)

    blocks = []
    idx = 0
    # Keep pointer for fallback file assignment
    files_iter = iter(files)

    for r in range(1, rows+1):
        for c in range(1, cols+1):
            # build filename from template
            # Replace %1 with row padded, %2 with col padded, or use typical patterns
            row_pad = pad(r, index_width)
            col_pad = pad(c, index_width)
            fname = image_file_template.replace('%1', row_pad).replace('%2', col_pad)
            # if file exists in images_dir use it, else try other common names
            file_path = images_dir / fname
            if not file_path.exists():
                # try IMG_r_c.jpg variants
                alt = f'IMG{row_pad}x{col_pad}.jpg'
                if (images_dir / alt).exists():
                    file_path = images_dir / alt
                else:
                    # fallback: take next file from list
                    try:
                        nxt = next(files_iter)
                        file_path = images_dir / nxt
                    except StopIteration:
                        file_path = None
            if file_path is None or not file_path.exists():
                # skip tile
                continue

            # generate link in Blocks/L00
            dest = blocks_folder / file_path.name
            try:
                if not dest.exists():
                    # create hard link if possible
                    os.link(str(file_path), str(dest))
            except Exception:
                # fallback to copy
                shutil.copy2(str(file_path), str(dest))

            x = 0
            y = 0
            # get coords if present
            key_r = str(r).zfill(3)
            key_c = str(c).zfill(3)
            if (r, c) in coords:
                x, y = coords[(r, c)]
            else:
                # approximate based on step sizes
                stepw = int(float(general.get('StepWidth', general.get('FieldWidth', '0'))))
                steph = int(float(general.get('StepHeight', general.get('FieldHeight', '0'))))
                x = (c-1) * stepw
                y = (r-1) * steph

            tile = {
                'Index': idx,
                'Level': 0,
                'Coloumn': c-1,
                'Row': r-1,
                'CoreX': x,
                'CoreY': y,
                'CoreWidth': image_width,
                'CoreHeight': image_height,
                'ImageX': x,
                'ImageY': y,
                'ImageWidth': image_width,
                'ImageHeight': image_height,
                'ImageName': file_path.name,
                'BlueBackGround': 240.0,
                'GreedBackGround': 240.0,
                'RedBackGround': 240.0
            }
            blocks.append(tile)
            idx += 1

    # write BlocksJson.json
    blocks_json_path = folder / 'BlocksJson.json'
    with blocks_json_path.open('w', encoding='utf-8') as f:
        json.dump(blocks, f, indent=2)

    # also write into Data/BlocksJson.json
    data_folder = folder / 'Data'
    data_folder.mkdir(exist_ok=True)
    with (data_folder / 'BlocksJson.json').open('w', encoding='utf-8') as f:
        json.dump(blocks, f, indent=2)

    # build main metadata json
    sample_basic = {
        'SampleId': general.get('SlideID', 'unknown'),
        'SampleType': general.get('SlideType', ''),
        'Scaninformation': {
            'Columns': cols,
            'Rows': rows,
            'FieldCount': idx,
            'BlockLevelCount': 1,
            'BlockColumns': [cols],
            'BlockRows': [rows],
            'BlockCoreSizeWidth': image_width,
            'BlockCoreSizeHeight': image_height,
            'OverViewSizeWidth': 0,
            'OverViewSizeHeight': 0,
            'PriorStitchingParametersA': 1.0,
            'PriorStitchingParametersB': 0.0,
            'PriorStitchingParametersC': 0.0,
            'PriorStitchingParametersD': 1.0,
            'ColorCameraResolution': f'{image_width},{image_height}'
        }
    }

    main = {
        'SampleBasicJson': json.dumps(sample_basic)
    }

    main_json_path = folder / 'metadata_landingmed.json'
    with main_json_path.open('w', encoding='utf-8') as f:
        json.dump(main, f, indent=2)

    print('Generated:', blocks_json_path, 'and', main_json_path)
    print('Blocks images in:', blocks_folder)
    return 0


if __name__ == '__main__':
    if len(sys.argv) < 2:
        print('Usage: generate_landingmed_metadata.py <folder>')
        sys.exit(1)
    sys.exit(main(sys.argv[1]))
