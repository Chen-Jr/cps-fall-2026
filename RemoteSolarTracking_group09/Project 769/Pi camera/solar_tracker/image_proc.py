import logging
import numpy as np

logger = logging.getLogger(__name__)

# Try to import cv2, provide robust numpy fallbacks if unavailable
try:
    import cv2
    HAS_OPENCV = True
    logger.info("OpenCV (cv2) imported successfully.")
except ImportError:
    HAS_OPENCV = False
    logger.warning("OpenCV (cv2) not found. Running ImageProcessor with full NumPy fallback engine.")


class ImageProcessor:
    """
    Handles image processing filters, color space conversions, spatial windowing kernels,
    CLAHE, pseudocolor heatmaps, Depth of Field (DOF) blur, and adjustments on RGB numpy frames.
    """
    def __init__(self):
        self.enabled = True
        self.engine = "webgl"  # "webgl" (Client-side 0ms) or "pi" (Server-side)
        self.color_space = "RGB"  # "RGB", "BT.709", "BT.601", "Average", "YCrCb", "LogHDR", "HSV", "HLS", "XYZ", "LAB", "CMYK"

        self.brightness = 0.0  # -100 to 100
        self.contrast = 1.0    # 0.1 to 3.0
        self.ev = 0.0          # -3.0 to +3.0
        self.gamma = 1.0       # 0.1 to 3.0
        self.clahe_enabled = False
        self.wb_mode = "none"  # "none", "auto"

        self.filter_type = "none"  # "none", "box", "gaussian", "median", "bilateral", "unsharp_mask", "laplacian"
        self.kernel_size = 5
        self.window_type = "box"  # "box", "gaussian", "hanning", "hamming", "blackman"

        self.pseudocolor = "none"  # "none", "jet", "inferno", "viridis", "magma", "rainbow", "bone"

        # Edge Detection & Inspection Alignment State
        self.edge_mode = "none"  # "none", "canny", "scharr_x", "scharr_y", "scharr_mag", "gradient_phase", "contours"
        self.canny_auto_otsu = True
        self.canny_t1 = 50.0
        self.canny_t2 = 150.0
        self.contour_top_n = 1
        self.show_contour_reticles = True

        # Depth of Field (DOF) State
        self.dof_enabled = False
        self.aperture = 2.8
        self.focus_distance = 1.0
        self.dof_blur = 2.0

        # Precompute gamma LUT cache
        self._last_gamma = 1.0
        self._gamma_lut = self._build_gamma_lut(1.0)
        self._jet_lut = self._build_jet_lut()

    def set_dof(self, enabled: bool, aperture: float = 2.8, focus_distance: float = 1.0, blur: float = 2.0):
        """Set Depth of Field (DOF) settings."""
        self.dof_enabled = bool(enabled)
        self.aperture = max(0.1, float(aperture))
        self.focus_distance = max(0.1, float(focus_distance))
        self.dof_blur = max(0.0, float(blur))
        logger.info(
            f"ImageProcessor DOF set: enabled={self.dof_enabled}, "
            f"aperture=f/{self.aperture}, dist={self.focus_distance}m, blur={self.dof_blur}px"
        )

    def update_config(self, config: dict):
        """Update processor settings from DataChannel JSON command."""
        self.enabled = bool(config.get("enabled", True))
        self.engine = config.get("engine", "webgl")
        self.color_space = config.get("color_space", "RGB")

        adj = config.get("adjustments", {})
        self.brightness = float(adj.get("brightness", 0.0))
        self.contrast = float(adj.get("contrast", 1.0))
        self.ev = float(adj.get("ev", 0.0))
        self.gamma = float(adj.get("gamma", 1.0))
        self.clahe_enabled = bool(adj.get("clahe", False))
        self.wb_mode = adj.get("white_balance", "none")

        if abs(self.gamma - self._last_gamma) > 0.01:
            self._gamma_lut = self._build_gamma_lut(self.gamma)
            self._last_gamma = self.gamma

        flt = config.get("filter", {})
        self.filter_type = flt.get("type", "none")
        self.kernel_size = max(3, int(flt.get("kernel_size", 5)))
        if self.kernel_size % 2 == 0:
            self.kernel_size += 1
        self.window_type = flt.get("window_type", "box")

        fx = config.get("fx", {})
        self.pseudocolor = fx.get("pseudocolor", "none")

        edge = config.get("edge", {})
        self.edge_mode = edge.get("mode", "none")
        self.canny_auto_otsu = bool(edge.get("auto_otsu", True))
        self.canny_t1 = float(edge.get("t1", 50.0))
        self.canny_t2 = float(edge.get("t2", 150.0))
        self.contour_top_n = max(1, int(edge.get("top_n", 1)))
        self.show_contour_reticles = bool(edge.get("show_reticles", True))

        if "dof" in config:
            dof = config["dof"]
            self.set_dof(
                dof.get("enabled", False),
                dof.get("aperture", 2.8),
                dof.get("focus_distance", 1.0),
                dof.get("blur", 2.0),
            )

        logger.info(
            f"ImageProcessor updated: engine={self.engine}, space={self.color_space}, "
            f"filter={self.filter_type}, cmap={self.pseudocolor}, edge={self.edge_mode}"
        )

    def process(self, img_rgb: np.ndarray) -> np.ndarray:
        """Apply active pipeline to RGB uint8 frame array."""
        if not self.enabled:
            return img_rgb

        if self.engine == "webgl":
            if self.dof_enabled:
                return self.apply_dof(img_rgb)
            return img_rgb

        out = img_rgb.copy()
        out = self.convert_color_space(out, self.color_space)
        out = self.apply_adjustments(out)
        out = self.apply_filters(out)

        if self.pseudocolor != "none":
            out = self.apply_pseudocolor(out, self.pseudocolor)

        if self.edge_mode != "none":
            out = self.apply_edge_detection(out)

        if self.dof_enabled:
            out = self.apply_dof(out)

        return np.ascontiguousarray(out.clip(0, 255).astype(np.uint8))

    def convert_color_space(self, img: np.ndarray, space: str) -> np.ndarray:
        if space == "RGB":
            return img

        if space == "BT.709":
            gray = (0.2126 * img[:, :, 0] + 0.7152 * img[:, :, 1] + 0.0722 * img[:, :, 2]).astype(np.uint8)
            return np.stack([gray, gray, gray], axis=-1)

        elif space == "BT.601":
            if HAS_OPENCV:
                gray = cv2.cvtColor(img, cv2.COLOR_RGB2GRAY)
            else:
                gray = (0.299 * img[:, :, 0] + 0.587 * img[:, :, 1] + 0.114 * img[:, :, 2]).astype(np.uint8)
            return np.stack([gray, gray, gray], axis=-1)

        elif space == "Average":
            gray = np.mean(img, axis=2).astype(np.uint8)
            return np.stack([gray, gray, gray], axis=-1)

        elif space == "YCrCb":
            if HAS_OPENCV:
                return cv2.cvtColor(img, cv2.COLOR_RGB2YCrCb)
            else:
                mat = np.array([
                    [0.299, 0.587, 0.114],
                    [0.5, -0.418688, -0.081312],
                    [-0.168736, -0.331264, 0.5],
                ])
                transformed = np.dot(img.astype(float), mat.T)
                transformed[:, :, 1] += 128
                transformed[:, :, 2] += 128
                return transformed.clip(0, 255).astype(np.uint8)

        elif space == "HSV":
            return cv2.cvtColor(img, cv2.COLOR_RGB2HSV) if HAS_OPENCV else img

        elif space == "HLS":
            return cv2.cvtColor(img, cv2.COLOR_RGB2HLS) if HAS_OPENCV else img

        elif space == "XYZ":
            if HAS_OPENCV:
                return cv2.cvtColor(img, cv2.COLOR_RGB2XYZ)
            else:
                mat = np.array([
                    [0.412453, 0.357580, 0.180423],
                    [0.212671, 0.715160, 0.072169],
                    [0.019334, 0.119193, 0.950227],
                ])
                return np.dot(img.astype(float), mat.T).clip(0, 255).astype(np.uint8)

        elif space == "LAB":
            return cv2.cvtColor(img, cv2.COLOR_RGB2LAB) if HAS_OPENCV else img

        elif space == "CMYK":
            rgb_norm = img.astype(float) / 255.0
            k = 1.0 - np.max(rgb_norm, axis=2)
            c = (1.0 - rgb_norm[:, :, 0] - k) / (1.0 - k + 1e-6)
            m = (1.0 - rgb_norm[:, :, 1] - k) / (1.0 - k + 1e-6)
            y = (1.0 - rgb_norm[:, :, 2] - k) / (1.0 - k + 1e-6)
            return (np.stack([c, m, y], axis=2) * 255.0).clip(0, 255).astype(np.uint8)

        elif space == "LogHDR":
            norm = img.astype(float) / 255.0
            log_img = np.log1p(9.0 * norm) / np.log(10.0)
            return (log_img * 255.0).clip(0, 255).astype(np.uint8)

        return img

    def apply_adjustments(self, img: np.ndarray) -> np.ndarray:
        out = img.astype(np.float32)

        ev_scale = 2.0 ** self.ev
        out = (out * ev_scale) + self.brightness

        if self.contrast != 1.0:
            out = 128.0 + self.contrast * (out - 128.0)

        out = np.clip(out, 0, 255).astype(np.uint8)

        if self.gamma != 1.0:
            out = self._gamma_lut[out]

        if self.clahe_enabled:
            if HAS_OPENCV:
                clahe = cv2.createCLAHE(clipLimit=2.0, tileGridSize=(8, 8))
                if out.ndim == 3 and out.shape[2] == 3:
                    lab = cv2.cvtColor(out, cv2.COLOR_RGB2LAB)
                    lab[:, :, 0] = clahe.apply(lab[:, :, 0])
                    out = cv2.cvtColor(lab, cv2.COLOR_LAB2RGB)
                else:
                    out = clahe.apply(out)
            else:
                for ch in range(out.shape[2] if out.ndim == 3 else 1):
                    target = out[:, :, ch] if out.ndim == 3 else out
                    hist, _ = np.histogram(target.flatten(), 256, [0, 256])
                    cdf = hist.cumsum()
                    cdf_m = np.ma.masked_equal(cdf, 0)
                    if cdf_m.max() != cdf_m.min():
                        cdf_m = (cdf_m - cdf_m.min()) * 255 / (cdf_m.max() - cdf_m.min())
                    cdf_final = np.ma.filled(cdf_m, 0).astype("uint8")
                    if out.ndim == 3:
                        out[:, :, ch] = cdf_final[target]
                    else:
                        out = cdf_final[target]

        if self.wb_mode == "auto" and out.ndim == 3 and out.shape[2] == 3:
            avg_r = np.mean(out[:, :, 0]) + 1e-6
            avg_g = np.mean(out[:, :, 1]) + 1e-6
            avg_b = np.mean(out[:, :, 2]) + 1e-6
            avg_gray = (avg_r + avg_g + avg_b) / 3.0

            out[:, :, 0] = np.clip(out[:, :, 0] * (avg_gray / avg_r), 0, 255)
            out[:, :, 1] = np.clip(out[:, :, 1] * (avg_gray / avg_g), 0, 255)
            out[:, :, 2] = np.clip(out[:, :, 2] * (avg_gray / avg_b), 0, 255)

        return out

    def build_window_kernel(self, window_type: str, ksize: int) -> np.ndarray:
        if window_type == "hanning":
            w1d = np.hanning(ksize)
        elif window_type == "hamming":
            w1d = np.hamming(ksize)
        elif window_type == "blackman":
            w1d = np.blackman(ksize)
        elif window_type == "gaussian":
            ax = np.linspace(-(ksize // 2), ksize // 2, ksize)
            sigma = 0.3 * ((ksize - 1) * 0.5 - 1) + 0.8
            w1d = np.exp(-0.5 * np.square(ax) / np.square(sigma))
        else:
            w1d = np.ones(ksize)

        k2d = np.outer(w1d, w1d)
        return (k2d / (np.sum(k2d) + 1e-6)).astype(np.float32)

    def _numpy_blur(self, img: np.ndarray, ksize: int) -> np.ndarray:
        if ksize <= 1:
            return img
        pad = ksize // 2
        padded = np.pad(img, ((pad, pad), (pad, pad), (0, 0)), mode="edge")
        out = np.zeros_like(img, dtype=np.float32)
        h, w = img.shape[:2]
        for dy in range(ksize):
            for dx in range(ksize):
                out += padded[dy : dy + h, dx : dx + w]
        return (out / (ksize * ksize)).clip(0, 255).astype(np.uint8)

    def apply_filters(self, img: np.ndarray) -> np.ndarray:
        if self.filter_type == "none":
            return img

        ksize = self.kernel_size

        if HAS_OPENCV:
            if self.filter_type == "box":
                kernel = self.build_window_kernel(self.window_type, ksize)
                return cv2.filter2D(img, -1, kernel)
            elif self.filter_type == "gaussian":
                return cv2.GaussianBlur(img, (ksize, ksize), 0)
            elif self.filter_type == "median":
                return cv2.medianBlur(img, ksize)
            elif self.filter_type == "bilateral":
                return cv2.bilateralFilter(img, ksize, 75, 75)
            elif self.filter_type == "unsharp_mask":
                blurred = cv2.GaussianBlur(img, (ksize, ksize), 0)
                unsharp = cv2.addWeighted(img, 1.5, blurred, -0.5, 0)
                return np.clip(unsharp, 0, 255).astype(np.uint8)
            elif self.filter_type == "laplacian":
                lap = cv2.Laplacian(img, cv2.CV_16S, ksize=3)
                return cv2.convertScaleAbs(img.astype(np.int16) - lap)
        else:
            if self.filter_type in ("box", "gaussian", "median", "bilateral"):
                return self._numpy_blur(img, ksize)
            elif self.filter_type == "unsharp_mask":
                blurred = self._numpy_blur(img, ksize)
                unsharp = 1.5 * img.astype(float) - 0.5 * blurred.astype(float)
                return np.clip(unsharp, 0, 255).astype(np.uint8)

        return img

    def apply_pseudocolor(self, img: np.ndarray, colormap: str) -> np.ndarray:
        if img.ndim == 3:
            if HAS_OPENCV:
                gray = cv2.cvtColor(img, cv2.COLOR_RGB2GRAY)
            else:
                gray = (0.299 * img[:, :, 0] + 0.587 * img[:, :, 1] + 0.114 * img[:, :, 2]).astype(np.uint8)
        else:
            gray = img

        if HAS_OPENCV:
            cmap_map = {
                "jet": cv2.COLORMAP_JET,
                "inferno": cv2.COLORMAP_INFERNO,
                "viridis": cv2.COLORMAP_VIRIDIS,
                "magma": cv2.COLORMAP_MAGMA,
                "rainbow": cv2.COLORMAP_RAINBOW,
                "bone": cv2.COLORMAP_BONE,
            }
            flag = cmap_map.get(colormap.lower(), cv2.COLORMAP_JET)
            colorized_bgr = cv2.applyColorMap(gray, flag)
            return cv2.cvtColor(colorized_bgr, cv2.COLOR_BGR2RGB)
        else:
            return self._jet_lut[gray]

    def apply_dof(self, img: np.ndarray) -> np.ndarray:
        blur_px = int(self.dof_blur * (2.8 / max(0.1, self.aperture)))
        if blur_px <= 1:
            return img
        if blur_px % 2 == 0:
            blur_px += 1

        if HAS_OPENCV:
            return cv2.GaussianBlur(img, (blur_px, blur_px), 0)
        else:
            return self._numpy_blur(img, blur_px)

    def _build_gamma_lut(self, gamma: float) -> np.ndarray:
        inv_g = 1.0 / max(0.01, gamma)
        return np.array([((i / 255.0) ** inv_g) * 255.0 for i in range(256)]).clip(0, 255).astype(np.uint8)

    def _build_jet_lut(self) -> np.ndarray:
        lut = np.zeros((256, 3), dtype=np.uint8)
        for i in range(256):
            v = i / 255.0
            if v < 0.25:
                r, g, b = 0, int(255 * (v / 0.25)), 255
            elif v < 0.5:
                r, g, b = 0, 255, int(255 * (1.0 - (v - 0.25) / 0.25))
            elif v < 0.75:
                r, g, b = int(255 * ((v - 0.5) / 0.25)), 255, 0
            else:
                r, g, b = 255, int(255 * (1.0 - (v - 0.75) / 0.25)), 0
            lut[i] = [r, g, b]
        return lut

    def apply_edge_detection(self, img: np.ndarray) -> np.ndarray:
        if self.edge_mode == "none":
            return img

        if img.ndim == 3:
            if HAS_OPENCV:
                gray = cv2.cvtColor(img, cv2.COLOR_RGB2GRAY)
            else:
                gray = (0.299 * img[:, :, 0] + 0.587 * img[:, :, 1] + 0.114 * img[:, :, 2]).astype(np.uint8)
        else:
            gray = img

        if HAS_OPENCV:
            if self.edge_mode == "canny":
                if self.canny_auto_otsu:
                    otsu_val, _ = cv2.threshold(gray, 0, 255, cv2.THRESH_BINARY + cv2.THRESH_OTSU)
                    t2 = float(otsu_val)
                    t1 = 0.5 * float(otsu_val)
                else:
                    t1, t2 = self.canny_t1, self.canny_t2
                edges = cv2.Canny(gray, t1, t2)
                return cv2.cvtColor(edges, cv2.COLOR_GRAY2RGB)

            elif self.edge_mode.startswith("scharr"):
                gx = cv2.Scharr(gray, cv2.CV_64F, 1, 0)
                gy = cv2.Scharr(gray, cv2.CV_64F, 0, 1)
                if self.edge_mode == "scharr_x":
                    res = cv2.convertScaleAbs(gx)
                elif self.edge_mode == "scharr_y":
                    res = cv2.convertScaleAbs(gy)
                else:
                    mag = np.hypot(gx, gy)
                    res = cv2.convertScaleAbs(mag)
                return cv2.cvtColor(res, cv2.COLOR_GRAY2RGB)

            elif self.edge_mode == "gradient_phase":
                gx = cv2.Scharr(gray, cv2.CV_64F, 1, 0)
                gy = cv2.Scharr(gray, cv2.CV_64F, 0, 1)
                mag, angle = cv2.cartToPolar(gx, gy, angleInDegrees=True)
                hsv = np.zeros((gray.shape[0], gray.shape[1], 3), dtype=np.uint8)
                hsv[:, :, 0] = (angle / 2.0).astype(np.uint8)
                hsv[:, :, 1] = 255
                hsv[:, :, 2] = cv2.normalize(mag, None, 0, 255, cv2.NORM_MINMAX).astype(np.uint8)
                return cv2.cvtColor(hsv, cv2.COLOR_HSV2RGB)

            elif self.edge_mode == "contours":
                otsu_val, _ = cv2.threshold(gray, 0, 255, cv2.THRESH_BINARY + cv2.THRESH_OTSU)
                binary = cv2.Canny(gray, 0.5 * otsu_val, otsu_val)
                contours, _ = cv2.findContours(binary, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_SIMPLE)
                contours = sorted(contours, key=cv2.contourArea, reverse=True)[: self.contour_top_n]
                out_rgb = img.copy() if img.ndim == 3 else cv2.cvtColor(img, cv2.COLOR_GRAY2RGB)
                cv2.drawContours(out_rgb, contours, -1, (0, 255, 204), 2)

                if self.show_contour_reticles:
                    for cnt in contours:
                        x, y, w, h = cv2.boundingRect(cnt)
                        cv2.rectangle(out_rgb, (x, y), (x + w, y + h), (239, 68, 68), 1)
                        cx, cy = x + w // 2, y + h // 2
                        cv2.drawMarker(out_rgb, (cx, cy), (0, 255, 0), cv2.MARKER_CROSS, 12, 1)
                return out_rgb
        else:
            scharr_x_kernel = np.array([[-3, 0, 3], [-10, 0, 10], [-3, 0, 3]], dtype=float)
            scharr_y_kernel = np.array([[-3, -10, -3], [0, 0, 0], [3, 10, 3]], dtype=float)
            padded = np.pad(gray.astype(float), 1, mode="edge")
            gx = np.zeros_like(gray, dtype=float)
            gy = np.zeros_like(gray, dtype=float)
            for r in range(3):
                for c in range(3):
                    gx += padded[r : r + gray.shape[0], c : c + gray.shape[1]] * scharr_x_kernel[r, c]
                    gy += padded[r : r + gray.shape[0], c : c + gray.shape[1]] * scharr_y_kernel[r, c]
            if self.edge_mode == "scharr_x":
                res = np.clip(np.abs(gx), 0, 255).astype(np.uint8)
            elif self.edge_mode == "scharr_y":
                res = np.clip(np.abs(gy), 0, 255).astype(np.uint8)
            else:
                mag = np.hypot(gx, gy)
                res = np.clip(mag * (255.0 / (np.max(mag) + 1e-6)), 0, 255).astype(np.uint8)
            return np.stack([res, res, res], axis=-1)

        return img


image_processor = ImageProcessor()

