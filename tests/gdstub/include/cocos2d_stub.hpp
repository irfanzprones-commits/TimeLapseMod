// Hand-written stand-ins for the few cocos2d-x classes the glue touches (src/gd/*.cpp). Shapes follow
// geode/loader/include/Geode/cocos/ (the 2.2.3 fork Geode ships); anything the glue does not use is left out. Every signature
// carries the header and line (v6.0.0) it was copied from, relative to geode/loader/include/Geode/cocos/.
// Only declarations: this code is compiled with -fsyntax-only, never linked.
#pragma once
#include <string>

// ---- OpenGL (GL/gl.h, reached through Geode's platform/win32/CCGL.h, which includes GLEW). Declarations as the GL headers give them.
typedef unsigned int GLenum;
typedef unsigned char GLboolean;
typedef unsigned char GLubyte;
typedef int GLint;
typedef int GLsizei;
typedef float GLfloat;
#define GL_TRUE 1
#define GL_SCISSOR_BOX 0x0C10
#define GL_SCISSOR_TEST 0x0C11
#define GL_SRC_ALPHA 0x0302
#define GL_ONE_MINUS_SRC_ALPHA 0x0303
typedef void GLvoid;                    // platform/third_party/win32/OGLES/GL/glew.h:264
#define GL_NO_ERROR 0                   // :289
#define GL_UNSIGNED_BYTE 0x1401         // :608
#define GL_BGRA 0x80E1                  // :1201
GLenum glGetError(void);                // :921
void glReadPixels(GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, GLvoid* pixels);  // :1056
GLboolean glIsEnabled(GLenum cap);
void glEnable(GLenum cap);
void glDisable(GLenum cap);
void glGetIntegerv(GLenum pname, GLint* data);
void glScissor(GLint x, GLint y, GLsizei width, GLsizei height);
void glFinish(void);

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
};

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
};

// base_nodes/CCNode.h (line of each declaration in the comment)
class CCNode : public CCObject {
public:
	static CCNode* create(void);                                // :172
	virtual bool init();                                        // :167
	virtual void onEnter();                                     // :1421
	virtual void onExit();                                      // :1439
	virtual void visit();                                       // :1472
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
	virtual void ignoreAnchorPointForPosition(bool ignore);     // :580
	void scheduleUpdate(void);                                  // :1596
	void scheduleUpdateWithPriority(int priority);              // :1606
	void unscheduleUpdate(void);                                // :1612
	CCPoint convertToWorldSpace(const CCPoint& nodePoint);      // :1766
	void scheduleOnce(SEL_SCHEDULE selector, float delay);
	void setID(std::string id);  // Geode 6.0.0: CCNode.h:958
};

// base_nodes/CCNode.h:2009 (class), :2034 (setOpacity), :2041 (setColor)
class CCNodeRGBA : public CCNode {
public:
	virtual void setOpacity(GLubyte opacity);
	virtual void setColor(const ccColor3B& color);
};

class CCScene : public CCNode {};  // layers_scenes_transitions_nodes/CCScene.h:48

class CCLayer : public CCNode {};  // layers_scenes_transitions_nodes/CCLayer.h:68

// layers_scenes_transitions_nodes/CCLayer.h:283 (class), :313 (create), :335-336 (setColor, setOpacity)
class CCLayerColor : public CCLayer {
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
