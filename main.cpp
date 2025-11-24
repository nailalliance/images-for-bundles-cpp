/**
 * Compile with: 
 * g++ -o swatch_gen main.cpp $(Magick++-config --cppflags --cxxflags --ldflags --libs) -std=c++17
 * g++ -arch x86_64 -o swatch_gen main.cpp $(Magick++-config --cppflags --cxxflags --ldflags --libs) -std=c++17
 */

#include <Magick++.h>
#include <iostream>
#include <vector>
#include <string>
#include <filesystem>
#include <regex>
#include <cmath>
#include <fstream>
#include <memory>

namespace fs = std::filesystem;
using namespace Magick;

// ==========================================
// Service: ColorProfiles
// ==========================================
class ColorProfiles {
private:
    Blob m_srgbProfile;
    Blob m_cmykProfile;
    bool m_hasSrgb = false;
    bool m_hasCmyk = false;

public:
    ColorProfiles(const std::string& srgbPath, const std::string& cmykPath) {
        if (fs::exists(srgbPath)) {
            std::ifstream file(srgbPath, std::ios::binary);
            std::vector<char> buffer((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            m_srgbProfile = Blob(buffer.data(), buffer.size());
            m_hasSrgb = true;
        }
        if (fs::exists(cmykPath)) {
            std::ifstream file(cmykPath, std::ios::binary);
            std::vector<char> buffer((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            m_cmykProfile = Blob(buffer.data(), buffer.size());
            m_hasCmyk = true;
        }
    }

    const Blob& getSrgb() const { return m_srgbProfile; }
    const Blob& getCmyk() const { return m_cmykProfile; }
    bool hasSrgb() const { return m_hasSrgb; }
    bool hasCmyk() const { return m_hasCmyk; }
};

// ==========================================
// Service: ImageWrapper (Canvas)
// ==========================================
class ImageWrapper {
private:
    Magick::Image m_image;
    int m_width;
    int m_height;

public:
    ImageWrapper(int width, int height) : m_width(width), m_height(height) {
        m_image = Magick::Image(Geometry(width, height), Color("white"));
        m_image.magick("JPG");
    }

    Magick::Image& getInternal() { return m_image; }
    int getWidth() const { return m_width; }
    int getHeight() const { return m_height; }

    void compositeImage(const Magick::Image& composite, CompositeOperator op, double x, double y) {
        // SAFETY CHECK: Never composite an invalid/empty image
        if (composite.isValid() && composite.columns() > 0) {
            m_image.composite(composite, Geometry(0, 0, x, y), op);
        }
    }

    void saveImage(const std::string& path) {
        m_image.write(path);
    }
};

// ==========================================
// Service: Asset
// ==========================================
class Asset {
private:
    std::vector<std::string> m_assets;
    const ColorProfiles& m_profiles;

public:
    Asset(const ColorProfiles& profiles) : m_profiles(profiles) {}

    void addAsset(const std::string& path) {
        m_assets.push_back(path);
    }

    std::string getAssetPath(int index) {
        if (index < m_assets.size()) return m_assets[index];
        return "";
    }

    // Returns an empty image if loading fails
    Magick::Image loadAsset(int index, int width, int height, bool cropOnPath = false) {
        Magick::Image image; // Defaults to invalid/empty

        if (index >= m_assets.size()) return image;

        std::string url = m_assets[index];
        std::cout << "Loading: " << fs::path(url).filename() << std::endl;

        try {
            image.read(url);
        } catch (Magick::Exception& e) {
            std::cerr << "  [Error] Failed to read " << url << ": " << e.what() << std::endl;
            return image; // Return empty image, caller must check isValid()
        }

        // Apply Color Profiles
        if (image.colorSpace() == CMYKColorspace) {
            if (m_profiles.hasCmyk() && m_profiles.hasSrgb()) {
                image.profile("ICC", m_profiles.getCmyk());
                image.profile("ICC", m_profiles.getSrgb());
            } else {
                image.colorSpace(sRGBColorspace);
            }
        }

        // Apply Clipping Path
        if (cropOnPath) {
            try {
                image.clip();
                image.alphaChannel(SetAlphaChannel);
            } catch (Magick::Warning& w) {
                // Ignore missing clip path warnings
            }
        }

        image.trim();
        image.filterType(LanczosFilter);
        image.resize(Geometry(width, height)); 
        
        return image;
    }
};

// ==========================================
// Service: TexturedImage
// ==========================================
class TexturedImage {
private:
    Magick::Image m_texture;
    Magick::Image m_mask;
    Magick::Image m_clipper;
    bool m_valid = false;

public:
    TexturedImage(Magick::Image texture, std::string maskPath, std::string clipperPath) 
        : m_texture(texture) {
        
        try {
            m_mask.read(maskPath);
            m_clipper.read(clipperPath);
            // Ensure inputs are valid
            if (m_texture.isValid() && m_mask.isValid() && m_clipper.isValid()) {
                m_valid = true;
            }
        } catch (Magick::Exception& e) {
            std::cerr << "  [Error] TexturedImage resources failed: " << e.what() << std::endl;
            m_valid = false;
        }
    }

    Magick::Image draw() {
        if (!m_valid) return m_texture; // Return unprocessed texture if setup failed

        try {
            // --- Step 1: The Shading (Hard Light) ---
            Magick::Image canvas(Geometry(m_mask.columns(), m_mask.rows()), Color("transparent"));
            canvas.type(TrueColorAlphaType);
            
            double x = 0; 
            double y = -1.0 * (double(m_texture.rows()) / 3.0);
            
            // Composite texture onto canvas
            canvas.composite(m_texture, Geometry(0,0, x, y), OverCompositeOp);
            m_texture = canvas;

            // Apply Mask Shading
            m_texture.composite(m_mask, 0, 0, HardLightCompositeOp);

            // Glare Layer
            Magick::Image glareLayer = m_mask;
            glareLayer.blackThreshold("98%"); // String literal for IM7
            m_texture.composite(glareLayer, 0, 0, ScreenCompositeOp);

            // --- Step 2: The Cropping (Clipping) ---
            m_clipper.alphaChannel(ActivateAlphaChannel);
            m_clipper.blackThreshold("5%"); // String literal
            m_clipper.whiteThreshold("5%");

            // IM7 Fix: Convert Intensity to Alpha
            m_clipper.alphaChannel(CopyAlphaChannel); 

            m_texture.alphaChannel(SetAlphaChannel);
            m_texture.composite(m_clipper, 0, 0, CopyAlphaCompositeOp);

        } catch (Magick::Exception& e) {
            std::cerr << "  [Error] TexturedImage draw failed: " << e.what() << std::endl;
        }

        return m_texture;
    }
};

// ==========================================
// Service: GelishLacquerSwatch
// ==========================================
class GelishLacquerSwatch {
private:
    ImageWrapper& m_image;
    Asset& m_swatches;
    Asset& m_bottles;
    std::string m_publicDir;

public:
    GelishLacquerSwatch(ImageWrapper& image, Asset& swatches, Asset& bottles, std::string publicDir)
        : m_image(image), m_swatches(swatches), m_bottles(bottles), m_publicDir(publicDir) {}

    void draw() {
        // Description
        try {
            Magick::Image description;
            std::string descPath = m_publicDir + "/images/gelish-swatch-mt-info.png";
            if (fs::exists(descPath)) {
                description.read(descPath);
                m_image.compositeImage(description, OverCompositeOp, 0, 0); 
            }
        } catch (Magick::Exception& e) {
            std::cerr << "  [Warning] Could not load info overlay." << std::endl;
        }

        // Swatch
        double swatchW = m_image.getWidth() * 0.78;
        double swatchH = m_image.getHeight() * 0.78;
        Magick::Image swatch = m_swatches.loadAsset(0, swatchW, swatchH, true);
        
        m_image.compositeImage(swatch, OverCompositeOp, 
            m_image.getWidth() * 0.425, 
            m_image.getHeight() * 0.11
        );

        // Hand Base
        try {
            Magick::Image handBase;
            handBase.read(m_publicDir + "/images/hand/hand-base.png");
            m_image.compositeImage(handBase, OverCompositeOp, 0, 0);
        } catch (...) {}

        // Bottle
        double bottleW = m_image.getWidth() * 0.2505;
        double bottleH = m_image.getHeight() * 0.6905;
        Magick::Image bottle = m_bottles.loadAsset(0, bottleW, bottleH, true);
        
        m_image.compositeImage(bottle, OverCompositeOp, 
            m_image.getWidth() * 0.621, 
            m_image.getHeight() * 0.09
        );

        // Hand Fingers
        try {
            Magick::Image handFingers;
            handFingers.read(m_publicDir + "/images/hand/hand-fingers.png");
            m_image.compositeImage(handFingers, OverCompositeOp, 0, 0);
        } catch (...) {}

        // Nails
        std::string mask = m_publicDir + "/images/hand/nailshape-grey.png";
        std::string clipper = m_publicDir + "/images/hand/nailshape.png";
        
        // Load raw texture for masking
        std::string texturePath = m_swatches.getAssetPath(0);
        if (!texturePath.empty() && fs::exists(texturePath) && fs::exists(mask) && fs::exists(clipper)) {
            try {
                Magick::Image textureRaw;
                textureRaw.read(texturePath);
                
                TexturedImage texturedImg(textureRaw, mask, clipper);
                Magick::Image maskedResult = texturedImg.draw();

                m_image.compositeImage(maskedResult, OverCompositeOp, 0, 0);
            } catch (Magick::Exception& e) {
                std::cerr << "  [Error] Failed to generate textured nail: " << e.what() << std::endl;
            }
        } else {
            std::cerr << "  [Error] Missing resources for nail texture (Mask or Clipper not found)." << std::endl;
        }
    }
};

// ==========================================
// Main Command
// ==========================================
int main(int argc, char **argv) {
    Magick::InitializeMagick(*argv);

    if (argc < 4) {
        std::cerr << "Usage: " << argv[0] << " --swatch <path> --asset <path> --output <dir>" << std::endl;
        return 1;
    }

    std::vector<std::string> swatches;
    std::vector<std::string> assets;
    std::string outputDir;

    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if (arg == "--swatch" && i + 1 < argc) swatches.push_back(argv[++i]);
        if (arg == "--asset" && i + 1 < argc) assets.push_back(argv[++i]);
        if (arg == "--output" && i + 1 < argc) outputDir = argv[++i];
    }

    // UPDATE THIS PATH TO YOUR ACTUAL PROJECT ROOT
    std::string projectRoot = "."; 

    ColorProfiles profiles(
        projectRoot + "/profiles/srgb.icc", 
        projectRoot + "/profiles/cmyk.icc"
    );

    for (size_t i = 0; i < swatches.size(); ++i) {
        if (i >= assets.size()) break;

        std::string swatchPath = swatches[i];
        std::string bottlePath = assets[i];
        std::string filename = fs::path(bottlePath).filename().string() + ".jpg";
        std::string fullOutputPath = outputDir + "/" + filename;

        std::cout << "Processing [" << (i+1) << "/" << swatches.size() << "]: " << filename << std::endl;

        try {
            ImageWrapper image(2000, 2000);

            Asset swatchAsset(profiles);
            swatchAsset.addAsset(swatchPath);

            Asset bottleAsset(profiles);
            bottleAsset.addAsset(bottlePath);

            GelishLacquerSwatch drawer(image, swatchAsset, bottleAsset, projectRoot + "/public");
            drawer.draw();

            image.saveImage(fullOutputPath);
        } catch (std::exception& e) {
            std::cerr << "  [FATAL] Failed to process image: " << e.what() << std::endl;
        } catch (...) {
            std::cerr << "  [FATAL] Unknown error occurred." << std::endl;
        }
    }

    return 0;
}