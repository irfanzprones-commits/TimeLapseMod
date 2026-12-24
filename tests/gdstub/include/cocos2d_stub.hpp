// Hand-written stand-ins for the few cocos2d-x classes the glue touches (src/gd/*.cpp). Shapes follow
// geode/loader/include/Geode/cocos/ (the 2.2.3 fork Geode ships); anything the glue does not use is left out. Every signature
// carries the header and line (v6.0.0) it was copied from, relative to geode/loader/include/Geode/cocos/.
// Only declarations: this code is compiled with -fsyntax-only, never linked.
#pragma once
#include <cstddef>
#include <string>

// ---- OpenGL (GL/gl.h, reached through Geode's platform/win32/CCGL.h, which includes GLEW). Declarations as the GL headers give them.
typedef unsigned int GLenum;
typedef unsigned char GLboolean;
typedef unsigned char GLubyte;
typedef int GLint;
typedef int GLsizei;
typedef float GLfloat;
typedef unsigned int GLuint;            // glew.h:251
typedef void GLvoid;                    // :264
typedef ptrdiff_t GLintptr;             // :1646
typedef ptrdiff_t GLsizeiptr;           // :1647
#define GL_FALSE 0                      // :285
#define GL_ONE 1                        // :293
#define GL_TRIANGLES 0x0004             // :301
#define GL_UNSIGNED_INT 0x1405          // :612
#define GL_FLOAT 0x1406                 // :613
#define GL_ARRAY_BUFFER 0x8892          // :1615
#define GL_ELEMENT_ARRAY_BUFFER 0x8893  // :1616
#define GL_STREAM_DRAW 0x88E0           // :1635
#define GL_STATIC_DRAW 0x88E4           // :1638
// GL 1.5 / 2.0 entry points: the real header makes them GLEW function pointers (:1670-1672, :1673, :1676, :1969), with these types
// (:1650-1652, :1875); Geode links glew32.lib (cmake/Platform.cmake) and loader/src/ui/nodes/Label.cpp calls them the same way.
void glBindBuffer(GLenum target, GLuint buffer);
void glBufferData(GLenum target, GLsizeiptr size, const GLvoid* data, GLenum usage);
void glBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, const GLvoid* data);
void glDeleteBuffers(GLsizei n, const GLuint* buffers);
void glGenBuffers(GLsizei n, GLuint* buffers);
void glVertexAttribPointer(GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride, const GLvoid* pointer);
void glDrawElements(GLenum mode, GLsizei count, GLenum type, const GLvoid* indices);  // :886
#define GL_TRUE 1
#define GL_SCISSOR_BOX 0x0C10
#define GL_SCISSOR_TEST 0x0C11
#define GL_SRC_ALPHA 0x0302
#define GL_ONE_MINUS_SRC_ALPHA 0x0303
typedef void GLvoid;                    // platform/third_party/win32/OGLES/GL/glew.h:264
#define GL_NO_ERROR 0                   // :289
#define GL_UNSIGNED_BYTE 0x1401         // :608
#define GL_BGRA 0x80E1                  // :1201
#define GL_RGBA 0x1908                  // :652
GLenum glGetError(void);                // :921
void glReadPixels(GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, GLvoid* pixels);  // :1056
GLboolean glIsEnabled(GLenum cap);
void glEnable(GLenum cap);
void glDisable(GLenum cap);
void glGetIntegerv(GLenum pname, GLint* data);
void glScissor(GLint x, GLint y, GLsizei width, GLsizei height);
void glFinish(void);

namespace geode {
// ui/Layout.hpp:387-397
enum class Anchor { Center, TopLeft, Top, TopRight, Right, BottomRight, Bottom, BottomLeft, Left };
}

namespace cocos2d {

class CCObject;
typedef void (CCObject::*SEL_SCHEDULE)(float);

class CCObject {
public:
	virtual ~CCObject();
	CCObject* autorelease();
	void retain();
	void release();
};

// cocoa/CCGeometry.h:58-59 (CCPoint), :319-320 (CCSize)
struct CCPoint {
	float x = 0.f;
	float y = 0.f;
	constexpr CCPoint() = default;
	constexpr CCPoint(float px, float py) : x(px), y(py) {}
};
struct CCSize {
	float width = 0.f;
	float height = 0.f;
	constexpr CCSize() = default;
	constexpr CCSize(float w, float h) : width(w), height(h) {}
};

// cocoa/CCGeometry.h:524 and support/CCPointExtension.h:60 (macros, as the real headers have them)
#define CCPointMake(x, y) CCPoint((float)(x), (float)(y))
#define ccp(__X__, __Y__) cocos2d::CCPointMake((float)(__X__), (float)(__Y__))

// include/ccTypes.h:41-46, :111-117
struct ccColor3B {
	GLubyte r, g, b;
};
struct ccColor4B {
	GLubyte r, g, b, a;
};
// include/ccTypes.h:130-135 (ccColor4F), :338-344 (ccBlendFunc)
struct ccColor4F {
	GLfloat r;
	GLfloat g;
	GLfloat b;
	GLfloat a;
};
struct ccBlendFunc {
	GLenum src;
	GLenum dst;
};

// cocoa/CCAffineTransform.h:31-34 (struct), :39 / :42 (the Make and ApplyAffineTransform macros), :53 (Concat)
struct CCAffineTransform {
	float a, b, c, d;
	float tx, ty;
};
CCAffineTransform __CCAffineTransformMake(float a, float b, float c, float d, float tx, float ty);
CCPoint __CCPointApplyAffineTransform(const CCPoint& point, const CCAffineTransform& t);
#define CCAffineTransformMake __CCAffineTransformMake
#define CCPointApplyAffineTransform __CCPointApplyAffineTransform
CCAffineTransform CCAffineTransformConcat(const CCAffineTransform& t1, const CCAffineTransform& t2);

// include/ccTypes.h:197-201 (ccVertex3F), :213-216 (ccTex2F), :273 (ccV3F_C4B_T2F: vertices, colors, texCoords), :312-321 (the quad: tl, bl, tr, br)
struct ccVertex3F {
	GLfloat x, y, z;
};
struct ccTex2F {
	GLfloat u, v;
};
struct ccV3F_C4B_T2F {
	ccVertex3F vertices;
	ccColor4B colors;
	ccTex2F texCoords;
};
struct ccV3F_C4B_T2F_Quad {
	ccV3F_C4B_T2F tl, bl, tr, br;
};
// include/ccTypes.h:48-53 (ccHSVValue)
struct ccHSVValue {
	float h, s, v;
	bool absoluteSaturation, absoluteBrightness;
};

// ccCArray.h
typedef struct _ccArray {
	unsigned int num, max;
	unsigned int childIndex;
	CCObject** arr;
} ccArray;

class CCArray : public CCObject {
public:
	unsigned int count() const;
	CCObject* objectAtIndex(unsigned int index);
	CCObject* lastObject();
	ccArray* data;
};

// textures/CCTexture2D.h:268 (getContentSizeInPixels)
class CCTexture2D : public CCObject {
public:
	const CCSize& getContentSizeInPixels();
	// textures/CCTexture2D.h:54 (kCCTexture2DPixelFormat_RGBA8888), :145 (initWithData), :270 (hasPremultipliedAlpha), :289 (CC_PROPERTY_READONLY
	// (GLuint, m_uName, Name): getName), :296 (CC_PROPERTY_READONLY(CCSize, m_tContentSize, ContentSize): getContentSize)
	enum CCTexture2DPixelFormat { kCCTexture2DPixelFormat_RGBA8888 };
	bool initWithData(const void* data, CCTexture2DPixelFormat pixelFormat, unsigned int pixelsWide, unsigned int pixelsHigh, const CCSize& contentSize);
	bool hasPremultipliedAlpha();
	GLuint getName();
	const CCSize& getContentSize();
};
typedef CCTexture2D::CCTexture2DPixelFormat CCTexture2DPixelFormat;
constexpr CCTexture2DPixelFormat kCCTexture2DPixelFormat_RGBA8888 = CCTexture2D::kCCTexture2DPixelFormat_RGBA8888;

// textures/CCTextureCache.h:96 (sharedTextureCache), :111 (addImage)
class CCTextureCache : public CCObject {
public:
	static CCTextureCache* sharedTextureCache();
	CCTexture2D* addImage(const char* fileimage, bool skipSuffix);
};

// shaders/CCGLProgram.h:101 (class), :142 (use), :247 (setUniformsForBuiltins), :44-46 (the attribute indices), :64 (kCCShader_PositionTextureColor);
// shaders/CCShaderCache.h:62 (sharedShaderCache), :78 (programForKey); shaders/ccGLStateCache.h:46-50 (attribute flags), :153 (ccGLEnable, with the
// ccGLServerState enum of :54-65), :92 (ccGLBlendFunc), :116 (ccGLEnableVertexAttribs), :122 (ccGLBindTexture2D); include/ccMacros.h:88-89
class CCGLProgram : public CCObject {
public:
	void use();
	void setUniformsForBuiltins();
};
class CCShaderCache : public CCObject {
public:
	static CCShaderCache* sharedShaderCache();
	CCGLProgram* programForKey(const char* key);
};
enum { kCCVertexAttrib_Position, kCCVertexAttrib_Color, kCCVertexAttrib_TexCoords, kCCVertexAttrib_MAX };
enum { kCCVertexAttribFlag_None = 0, kCCVertexAttribFlag_Position = 1 << 0, kCCVertexAttribFlag_Color = 1 << 1, kCCVertexAttribFlag_TexCoords = 1 << 2,
       kCCVertexAttribFlag_PosColorTex = (1 << 0) | (1 << 1) | (1 << 2) };
typedef int ccGLServerState;
#define kCCShader_PositionTextureColor "ShaderPositionTextureColor"
void ccGLEnable(ccGLServerState flags);
void ccGLBlendFunc(GLenum sfactor, GLenum dfactor);
void ccGLEnableVertexAttribs(unsigned int flags);
void ccGLBindTexture2D(GLuint textureId);
#define CC_BLEND_SRC GL_ONE
#define CC_BLEND_DST GL_ONE_MINUS_SRC_ALPHA

// sprite_nodes/CCSpriteFrame.h:83 (getOriginalSize), :88 (getTexture)
class CCSpriteFrame : public CCObject {
public:
	const CCSize& getOriginalSize(void);
	CCTexture2D* getTexture(void);
};

// sprite_nodes/CCSpriteFrameCache.h:150 (spriteFrameByName), :156 (sharedSpriteFrameCache)
class CCSpriteFrameCache : public CCObject {
public:
	CCSpriteFrame* spriteFrameByName(const char* pszName);
	static CCSpriteFrameCache* sharedSpriteFrameCache(void);
};

// platform/CCEGLViewProtocol.h:126; platform/win32/CCEGLView.h:44 (CCEGLView : CCEGLViewProtocol)
class CCEGLView : public CCObject {
public:
	virtual void setScissorInPoints(float x, float y, float w, float h);
};

class CCScene;

// CCDirector.h:148 (getRunningScene), :166 (getOpenGLView), :222 (getWinSize), :480 (sharedDirector)
class CCDirector : public CCObject {
public:
	CCScene* getRunningScene(void);
	CCEGLView* getOpenGLView(void);
	CCSize getWinSize(void);
	static CCDirector* sharedDirector(void);
	inline float getContentScaleFactor(void);                   // :364
};

// base_nodes/CCNode.h (line of each declaration in the comment)
class CCNode : public CCObject {
public:
	static CCNode* create(void);                                // :172
	virtual bool init();                                        // :167
	virtual void onEnter();                                     // :1421
	virtual void onExit();                                      // :1439
	virtual void visit();                                       // :1472
	void addChildAtPosition(CCNode* child, geode::Anchor anchor, CCPoint const& offset = CCPoint(), bool useAnchorLayout = true);  // CCNode.h:1094
	virtual void draw(void);                                    // :1467
	virtual void update(float delta);                           // :1694
	virtual void addChild(CCNode* child);                       // :603
	virtual void addChild(CCNode* child, int zOrder);           // :612
	virtual void removeFromParent();                            // :704
	virtual void removeFromParentAndCleanup(bool cleanup);      // :711
	virtual CCNode* getParent();                                // :680
	virtual void setScale(float scale);                         // :284
	virtual void setScaleX(float fScaleX);                      // :248
	virtual void setScaleY(float fScaleY);                      // :266
	virtual void setPosition(const CCPoint& position);          // :321
	virtual void setAnchorPoint(const CCPoint& anchorPoint);    // :419
	virtual bool isRunning();                                   // :1358
	virtual void setRotation(float fRotation);                  // :485
	virtual void setContentSize(const CCSize& contentSize);     // :446
	virtual const CCSize& getContentSize() const;               // :454
	virtual void setVisible(bool visible);                      // :466
	virtual bool isVisible();                                   // :474
	virtual int getZOrder();                                    // :215
	virtual CCArray* getChildren();                             // :643
	virtual const CCPoint& getAnchorPointInPoints();            // :436
	virtual const CCPoint& getPosition();                       // :329
	virtual const CCAffineTransform nodeToParentTransform(void);  // :1726
	virtual CCGLProgram* getShaderProgram();                    // :1322
	virtual void setShaderProgram(CCGLProgram* pShaderProgram);  // :1334
	virtual void ignoreAnchorPointForPosition(bool ignore);     // :580
	void scheduleUpdate(void);                                  // :1596
	void scheduleUpdateWithPriority(int priority);              // :1606
	void unscheduleUpdate(void);                                // :1612
	CCPoint convertToWorldSpace(const CCPoint& nodePoint);      // :1766
	CCPoint convertToNodeSpace(const CCPoint& worldPoint);      // :1761
	void scheduleOnce(SEL_SCHEDULE selector, float delay);
	void setID(std::string id);  // Geode 6.0.0: CCNode.h:958
protected:
	CCGLProgram* m_pShaderProgram;      // :1951
	ccGLServerState m_eGLServerState;   // :1953
};

// base_nodes/CCNode.h:2009 (class), :2034 (setOpacity), :2041 (setColor)
struct CCRect {  // cocoa/CCGeometry.h
	CCPoint origin;
	CCSize size;
};

class CCNodeRGBA : public CCNode {
public:
	virtual void setOpacity(GLubyte opacity);
	virtual void setColor(const ccColor3B& color);
	virtual GLubyte getDisplayedOpacity();                       // :2033
	virtual const ccColor3B& getDisplayedColor();                // :2040
};

class CCScene : public CCNode {};  // layers_scenes_transitions_nodes/CCScene.h:48

// layers_scenes_transitions_nodes/CCLayer.h: :103 (ccTouchBegan and the three after it), :131 (registerWithTouchDispatcher), :144-150 (setTouchEnabled,
// setTouchMode, setTouchPriority), :166 (setKeypadEnabled), :183 (keyBackClicked); touch_dispatcher/CCTouch.h:51 (getLocation); CCTouchDelegate.h:52 (ccTouchesMode)
class CCTouch : public CCObject {
public:
	CCPoint getLocation() const;
};
class CCEvent : public CCObject {};
enum ccTouchesMode { kCCTouchesAllAtOnce, kCCTouchesOneByOne };
class CCLayer : public CCNode {
public:
	virtual bool init();
	virtual bool ccTouchBegan(CCTouch* pTouch, CCEvent* pEvent);
	virtual void ccTouchMoved(CCTouch* pTouch, CCEvent* pEvent);
	virtual void ccTouchEnded(CCTouch* pTouch, CCEvent* pEvent);
	virtual void ccTouchCancelled(CCTouch* pTouch, CCEvent* pEvent);
	virtual void registerWithTouchDispatcher(void);
	virtual void setTouchEnabled(bool value);
	virtual void setTouchMode(ccTouchesMode mode);
	virtual void setTouchPriority(int priority);
	virtual void setKeypadEnabled(bool value);
	virtual void keyBackClicked(void);
};
// menu_nodes/CCMenuItem.h:55 (CCMenuItem: a CCNodeRGBA; setEnabled), CCMenu.h:56 (CCMenu: a CCLayerRGBA), :76 (create), :160 (setHandlerPriority),
// layers_scenes_transitions_nodes/CCLayer.h (CCLayerRGBA: a CCLayer)
class CCLayerRGBA : public CCLayer {};
class CCMenuItem : public CCNodeRGBA {
public:
	virtual void setEnabled(bool value);
};
class CCMenuItemSprite : public CCMenuItem {};
class CCMenu : public CCLayerRGBA {
public:
	static CCMenu* create();
	void setHandlerPriority(int newPriority);
};

// layers_scenes_transitions_nodes/CCLayer.h:283 (class), :313 (create), :335-336 (setColor, setOpacity)
class CCLayerColor : public CCLayerRGBA {
public:
	static CCLayerColor* create(const ccColor4B& color, GLfloat width, GLfloat height);
	virtual void setColor(const ccColor3B& color);
	virtual void setOpacity(GLubyte opacity);
};

// sprite_nodes/CCSprite.h:82 (class), :146 (createWithSpriteFrame), :288-289 (setScaleX/Y), :390 (setDisplayFrame),
// :491 (setFlipX), :510 (setFlipY); setVisible :310, setColor :316, setOpacity :318, setRotation :294 override the node's
class CCSprite : public CCNodeRGBA {
public:
	static CCSprite* createWithSpriteFrame(CCSpriteFrame* pSpriteFrame);
	virtual void setDisplayFrame(CCSpriteFrame* pNewFrame);
	void setFlipX(bool bFlipX);
	void setFlipY(bool bFlipY);
	virtual CCTexture2D* getTexture(void);                       // CCSprite.h:273
	static CCSprite* create(const char* pszFileName);            // :108
	static CCSprite* createWithSpriteFrameName(const char* pszSpriteFrameName);  // :157
	ccV3F_C4B_T2F_Quad getQuad(void);                            // :435 (inline in the real header)
	bool getDontDraw(void) const;                                // CC_SYNTHESIZE_NV(bool, m_bDontDraw, DontDraw)
};

// misc_nodes/CCRenderTexture.h:54 (class, derives CCNode), :62 (CC_PROPERTY(CCSprite*, m_pSprite, Sprite): getSprite), :86 (create(w, h),
// in points), :99 (beginWithClear), :113 (end)
class CCRenderTexture : public CCNode {
public:
	static CCRenderTexture* create(int w, int h);
	void beginWithClear(float r, float g, float b, float a);
	void end();
	virtual CCSprite* getSprite(void);
};

// sprite_nodes/CCSpriteBatchNode.h:63 (class), :97 (createWithTexture), :148 (addChild with z order)
class CCSpriteBatchNode : public CCNode {
public:
	static CCSpriteBatchNode* createWithTexture(CCTexture2D* tex, unsigned int capacity);
	virtual void addChild(CCNode* child, int zOrder);
	virtual void addChild(CCNode* child);
};

// draw_nodes/CCDrawNode.h:40 (BorderAlignment), :53 (class, derives CCNodeRGBA), :84 (create), :92 (drawDot), :95 (drawSegment),
// :103 (drawPolygon), :143 (clear), :154 (setBlendFunc). The declarations of the `GEODE_COMP_GD_VERSION > 22000` branch (the one
// GD 2.2091 takes): they return bool.
enum class BorderAlignment { Outside = 0, Center = 1, Inside = 2 };
class CCDrawNode : public CCNodeRGBA {
public:
	static CCDrawNode* create();
	bool drawDot(const CCPoint& pos, float radius, const ccColor4F& color);
	bool drawSegment(const CCPoint& from, const CCPoint& to, float radius, const ccColor4F& color);
	bool drawPolygon(CCPoint* verts, unsigned int count, const ccColor4F& fillColor, float borderWidth, const ccColor4F& borderColor,
	                 cocos2d::BorderAlignment alignment = BorderAlignment::Outside);
	void clear();
	void setBlendFunc(const ccBlendFunc& blendFunc);
};

// label_nodes/CCLabelBMFont.h:194 (class; really CCSpriteBatchNode + CCLabelProtocol + CCRGBAProtocol: the stand-in takes the
// RGBA calls from CCNodeRGBA), :221 (create), :234 (setString), :239 (setAnchorPoint), :244 (setScale), :252 (setOpacity), :258 (setColor)
class CCLabelBMFont : public CCNodeRGBA {
public:
	static CCLabelBMFont* create(const char* str, const char* fntFile);
	virtual void setString(const char* newString);
	virtual void setAnchorPoint(const CCPoint& var);
	virtual void setScale(float scale);
	virtual void setOpacity(GLubyte opacity);
	virtual void setColor(const ccColor3B& color);
};

} // namespace cocos2d

// base_nodes: keyboard_dispatcher/CCKeyboardDelegate.h:28 (KEY_Escape = 0x1B; an unscoped enum in namespace cocos2d)
namespace cocos2d {
typedef enum { KEY_Unknown = -0x01, KEY_None = 0x00, KEY_Escape = 0x1B } enumKeyCodes;
}

// CCObject.h:160
#define schedule_selector(...) (cocos2d::SEL_SCHEDULE)(&__VA_ARGS__)
