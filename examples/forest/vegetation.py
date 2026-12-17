"""Bake the generator's trees, ground cover, gravel and roadside survey team."""
import math
import random

import numpy as np
from PIL import Image, ImageDraw, ImageFilter


def populate(add, place, library, rng, height, road, assets, out):
    """Append vegetation and roadside details in the original deterministic order."""
    uniform = rng.uniform
    variation = random.Random(721)
    noise = np.random.default_rng(420)
    # Use the generator's tapered trunk and the actual centre lines of its main
    # boughs. Replace the solid filler cones with a pair of cutouts per bough.
    fir = library["fir"]
    trunk = fir[:18]
    trunk_faces = library["fir_faces"][np.max(library["fir_faces"], axis=1) < len(trunk)]
    # 9- and 8-sided stem sections, followed by 15 tiers of 12 branch sprays.
    tiers = fir[34:].reshape(15, 20+12*52, 3)
    sprays = tiers[:, 20:].reshape(180, 52, 3)
    roots = sprays[:, :6].mean(1)
    tips = sprays[:, 6:12].mean(1)
    atlas = Image.new("RGBA", (2048, 1024))
    draw = ImageDraw.Draw(atlas)


    def needles(canvas, start, end, width):
        """Paint a twig with drooping, forked secondary sprays and sparse tips."""
        x, y = start
        dx, dy = end[0]-x, end[1]-y
        canvas.line((*start, *end), (65, 65, 65, 255), max(1, int(width*.04)))
        for j in range(44):
            t = uniform(.03, 1)
            ax, ay = x+t*dx, y+t*dy
            side = (-1 if j%2 else 1)
            length = width*uniform(.3, 1.13)*(1-t**3)
            bx = ax+dx*uniform(.015, .12)
            by = ay+length*side
            light = rng.randint(95, 175) + (41 if side < 0 else 0)
            canvas.line((ax, ay, bx, by), (light,)*3+(255,), max(1, int(width*.047)))
            for k in range(17):
                f = uniform(.05, 1)
                px, py = ax+(bx-ax)*f, ay+(by-ay)*f
                vx = uniform(-.16, .22)*width
                vy = side*uniform(.04, .32)*width
                tone = min(255, light+rng.randint(-40, 39))
                canvas.line((px, py, px+vx, py+vy), (tone,)*3+(255,), max(1, int(width*.024)))


    # The left half holds the distant crown, grasses and ferns. The right half
    # holds four independent needle textures for close branches.
    draw.polygon([(251, 1023), (261, 1023), (256, 1)], (92,)*3+(255,))
    crown_rng = random.Random(771)
    for root, tip in zip(roots, tips):
        x, y = 256+1190*tip[0], 1016-1008*tip[1]
        # Vary the elevation and splay of the generator's original whorls.
        shift = crown_rng.uniform(-44, 44)*(1-tip[1])
        x = 256+(x-256)*crown_rng.uniform(.74, 1.15)
        y += shift + crown_rng.uniform(-17, 29)
        needles(draw, (256, 1016-1008*root[1]+shift), (x, y), 7+21*(1-tip[1]))
    for row in range(4):
        mid = 128+256*row
        needles(draw, (1030, mid), (1950, mid+uniform(-28, 28)), 72)
        for k in range(25):
            t = uniform(.12, .91)
            x = 1030+920*t
            needles(draw, (x, mid), (x+uniform(48, 134), mid+uniform(-86, 86)), 17)

    for j in range(96):
        x, y = uniform(560, 976), uniform(560, 998)
        w = uniform(1, 3)
        shade = rng.randint(105, 252)
        tip = x+uniform(-42, 42)
        drift = (x-768)*.17 + 42*math.cos(j*4)
        for k in range(9):
            t, f = k/9, (k+1)/9
            a = x+(tip-x)*t+drift*t*t
            b = x+(tip-x)*f+drift*f*f
            value = int(shade*(.48+.52*f))
            draw.line((a, 1023+(y-1023)*t, b, 1023+(y-1023)*f),
                      (value,)*3+(255,), max(1, int(3*w*(1-t))))
    for j in range(9):
        angle = uniform(-1.22, 1.22)
        length = uniform(180, 370)
        for k in range(29):
            t = k / 29
            x = 768 + .68*length*t*math.sin(angle)
            y = 510-length*math.sin(1.84*t)*(.88-.38*abs(angle))
            w = (24+21*abs(math.sin(angle)))*math.sin(math.pi*t)**.66
            for side in (-1, 1):
                tone = rng.randint(122, 245)
                reach = w*variation.uniform(.77, 1.19)
                tx, ty = x+side*reach, y-reach*(.64+.34*t)
                draw.polygon([(x, y), (x+side*reach*.56, y-2), (tx, ty),
                              (x+side*reach*.32, y-reach*.5)], (tone,)*3+(255,))
            draw.ellipse((x-2, y-4, x+2, y+4), (182,)*3+(255,))
    # Dilate luminance only into transparent texels. This keeps thin needles
    # from blackening at their edges when a mip level averages RGBA.
    lum = atlas.getchannel("R")
    edge = lum.filter(ImageFilter.MaxFilter(3))
    lum = Image.composite(lum, edge, atlas.getchannel("A"))
    Image.merge("RGBA", (lum, lum, lum, atlas.getchannel("A"))).save(out / "leaves.png")


    def cards(x, y, z, w, h, kind, tint):
        angle = uniform(0, math.pi)
        # Vary spread and lean across the two sides of the same tuft.
        for a in (angle, angle + variation.uniform(1.08, 2.05)):
            u, v = math.cos(a)*w/2, math.sin(a)*w/2
            if kind == 3:
                # Consume both earlier variation draws to preserve the nearby placements.
                variation.random()
                variation.random()
                spread = variation.uniform(.71, 1.19)
                # Keep both planes on one leader. Avoid a forked silhouette above the mist.
                lean = h*.036*math.sin(2*x+z)*math.cos(a-angle)
                grove = .5+.23*math.sin(.32*x+.21*z)+.27*math.cos(.148*x-.4*z)
                rise = h if z > -39 else h*(.35+grove)
                color = tint if z > -39 else tint*np.array([.66,.68,.71])
            else:
                lean = h*variation.uniform(-.42, .42)
                rise = h*variation.uniform(.68, 1.08)
                spread = variation.uniform(.81, 1.44)
                color = np.array([tint*.52, tint*.52, tint*1.28, tint*1.21])
            dx, dz = -math.sin(a)*lean, math.cos(a)*lean
            add([(x-u, y, z-v), (x+u, y, z+v),
                 (x+dx+spread*u, y+rise, z+dz+spread*v),
                 (x+dx-spread*u, y+rise, z+dz-spread*v)],
                [0, 1, 2, 0, 2, 3], kind, color, [(0, 1), (1, 1), (1, 0), (0, 0)])


    def conifer(x, y, z, h, width, tint, sapling=False):
        angle = uniform(0, math.tau)
        c, s = math.cos(angle), math.sin(angle)
        rotation = np.array([[c, 0, s], [0, 1, 0], [-s, 0, c]])
        lean = np.array([uniform(-.055, .055), 0, uniform(-.055, .055)])
        scale = np.array([width, h, width])
        base = np.array([x, y, z])
        pale = not sapling and (rng.random() < .19 or (x, z) in {(6, -4), (-5.7, -8)})
        bark = np.array([.73, .695, .61] if pale else [.36, .225, .156])*uniform(.78, 1.22)
        radius = uniform(.32, .61)*h
        p = trunk*[radius, h, radius]
        trunk_normals = trunk.copy()
        trunk_normals[:, 1] = 0
        trunk_normals /= np.linalg.norm(trunk_normals, axis=1, keepdims=True)
        add(p + base + p[:, 1:2]*lean, trunk_faces, 6, bark, normals=trunk_normals)
        # Reuse the generator's stem sections for visible wood beneath the sprays.
        # Place them along the existing branch axes after pruning.
        # Lift the live crown on older trees. Random thinning varies the openings
        # between the generator's whorls without replacing their branch pattern.
        lift = uniform(-.12, .04) if sapling else uniform(.04, .38)
        density = uniform(.42, .79) if not sapling else uniform(.58, .83)
        keep = np.array([rng.random() < density for _ in roots])
        if sapling:
            keep[-36:] = True
        # Growth and breakage vary by aspect and height on the same tree.
        # Use a second random stream to keep the road and survey team stable.
        lift *= variation.uniform(.16, .84)
        if sapling:
            lift = variation.uniform(-.16, -.023)
        if not sapling and z > -24 and x > 4:
            lift = max(lift, .24+.17*math.sin(x+z))
        a, b = roots[keep]*scale, tips[keep]*scale
        a[:, 1] += (h-a[:, 1])*lift
        b[:, 1] += (h-b[:, 1])*lift
        b[:, 1] += np.array([uniform(-.023, .032)*h for _ in b])
        # Shorter tips point upwards and keep the leader attached to its stem.
        b[:, 1] += np.maximum(0, roots[keep, 1]-.89)*h*.26
        n = len(a)
        level = roots[keep, 1]
        phi = np.arctan2(b[:, 2], b[:, 0])
        profile = variation.uniform(.09, .46)
        extent = 1.16 + .14*level + profile*np.cos(phi+angle)
        extent *= noise.uniform(.64, 1.42, n)
        extent *= variation.uniform(.89, 1.28) if sapling else variation.uniform(.9, 1.13)
        b[:, [0, 2]] *= extent[:, None]
        b[:, 1] += (a[:, 1]-b[:, 1])*noise.uniform(-.26, .38, n)
        # Loosen the horizontal rings in the source fir, retaining attached stems.
        offset = noise.uniform(-.033, .033, n)*h*(1-level)
        a[:, 1] += offset
        b[:, 1] += offset
        a = a@rotation + base + a[:, 1:2]*lean
        b = b@rotation + base + b[:, 1:2]*lean
        d = b-a
        if not sapling and abs(x-road(z)) < 11:
            for root, branch in zip(a[::3], d[::3]):
                across = np.array([-branch[2], 0, branch[0]])
                across /= np.linalg.norm(across)
                up = np.cross(across, branch)
                up /= np.linalg.norm(up)
                radius = .65*min(1.6, np.linalg.norm(branch))
                stem = trunk@np.stack([radius*across, branch, radius*up])
                normals = trunk_normals @ np.stack([across, branch, up])
                add(stem+root, trunk_faces, 6, bark*.78, normals=normals)
            # Scatter wood along the lower stem where the canopy thins.
            if x > 4 and -24 < z < 0:
                for k in range(21):
                    theta = k*2.4+x
                    f = .13+.008*k+.016*math.sin(theta*3)
                    axis = np.array([math.cos(theta), .14*math.sin(k*17), math.sin(theta)])
                    side = np.array([-axis[2], 0, axis[0]])
                    run = h*(.029+.024*math.cos(k*13+x))
                    basis = np.stack([side, axis, np.cross(side, axis)])
                    wood = trunk @ basis
                    add(wood*run+base+h*f*(lean+[0,1,0]), trunk_faces, 6, bark*.69,
                        normals=trunk_normals @ basis)
            # Retain dry branch bases below the living crown on mature trunks.
            for i in range(10):
                t = variation.uniform(.071, (.219+.781*lift))
                root = base + h*t*(lean+[0, 1, 0])
                phi = i*2.4 + angle
                length = variation.uniform(.012, .041)*h
                direction = np.array([math.cos(phi), variation.uniform(-.48, .36), math.sin(phi)])
                lateral = np.array([-math.sin(phi), 0, math.cos(phi)])
                up = np.cross(lateral, direction)
                axes = np.stack([lateral, direction, up])
                add(trunk@axes*length+root, trunk_faces, 6, bark*.67, normals=trunk_normals@axes)
        cross = np.column_stack((-d[:, 2], np.zeros(len(d)), d[:, 0]))
        down = np.zeros_like(cross)
        down[:, 1] = np.linalg.norm(d, axis=1)
        tilt = noise.uniform(-.22, .22, (n, 1))
        for across in (.42*cross+tilt*down, .38*down+tilt*cross):
            # Let the sprays droop partway along their length and taper at the tips.
            outer = across*.72
            p = np.stack((a-across, b-outer, b+outer, a+across), 1).reshape(-1, 3)
            uv = np.tile([[0, 1], [1, 1], [1, 0], [0, 0]], (len(a), 1)).astype(float)
            uv[:, 1] = (uv[:, 1]*.98+.01+np.repeat([rng.randrange(4) for _ in a], 4))/4
            colors = np.repeat([uniform(.67, 1.25)*tint for _ in a], 4, axis=0)
            ids = np.arange(len(a))[:, None]*4 + [0, 1, 2, 0, 2, 3]
            colors *= np.tile([[.64], [1.29], [1.22], [.68]], (n, 1))
            # Bend the two crossed billboards along the actual branch axis.
            pair = p.reshape(n, 4, 3)
            middle = (pair[:, [0, 3]] + pair[:, [1, 2]])*.5
            middle -= down[:, None, :]*noise.uniform(.058, .176, (n, 1, 1))
            curved = np.concatenate((pair, middle), axis=1)
            tc = uv.reshape(n, 4, 2)
            tc = np.concatenate((tc, (tc[:, [0, 3]] + tc[:, [1, 2]])*.5), axis=1)
            col = colors.reshape(n, 4, 3)
            col = np.concatenate((col, col[:, [1, 2]]*.82), axis=1)
            faces = np.arange(n)[:, None]*6 + [0, 4, 5, 0, 5, 3, 4, 1, 2, 4, 2, 5]
            add(curved.reshape(-1, 3), faces, 7, col.reshape(-1, 3), tc.reshape(-1, 2))
            # Fan out the uppermost whorls around their original trunk attachments.
            top = (level > .66) | ((level > .32) & (np.arange(n)%4 == 1))
            for shift in (-1, 1):
                branch = (p.reshape(-1, 4, 3)[top]-a[top, None])
                branch = branch @ [[.76, 0, .72*shift], [0, .77, 0], [-.72*shift, 0, .76]]
                branch[:, 1:3, 1] += shift*.19*down[top, None, 1]
                branch += a[top, None]
                branch[:, :, 1] += shift*.008*h
                select = np.repeat(top, 4)
                add(branch.reshape(-1, 3), ids[:len(branch)], 7, colors[select], uv[select])


    for j in range(4700):
        x, z = uniform(-125, 125), uniform(-155, 74)
        if j < 118:
            x, z = uniform(-26, 26), uniform(-52, 24)
        if (abs(x-road(z)) < 4.6 and -49 < z < 41) or (-10 < x < -1 and abs(z) < 5):
            continue
        if -54 < z < -10 and -.13*(5-z) < x < .66*(5-z):
            continue
        if 4 < x < 17 and -11 < z < 5 and x+.8*z < 12:
            continue
        y = height(x, z) - .41
        h = uniform(11, 24) if z > -53 else uniform(2.6, 6.2)
        if -99 < z < -86:
            h *= .17
        tint = np.array([uniform(.17, .26), .302, uniform(.17, .24)])*uniform(.69, 1.22)
        width = h*uniform(.62, 1.18)
        if abs(x-road(z)) < 16 and -46 < z < 20:
            conifer(x, y, z, h, width, tint)
        else:
            cards(x, y, z, .43*width, h, 3, tint)

    # Seed the far slopes separately so the foreground need not be overdrawn.
    for j in range(5300):
        x, z = uniform(-86, 121), uniform(-156, -54)
        h = uniform(2.6, 7.1)
        tint = np.array([.19, .28, .21])*uniform(.59, 1.16)
        h *= .065 if -103 < z < -86 and math.sin(x*.16+z*.07) > -.66 else .76
        cards(x, height(x, z)-.53, z, h*uniform(.4, .68), h, 3, tint)

    # Break the transition from closed canopy to the lookout with scattered stands.
    for x, z, h in [(6, -4, 16), (8, -6, 19), (-5.7, -8, 13), (7, -12, 11),
                    (-5.6, -23, 12), (-4, -27, 7), (16, -33, 4), (26, -34, 13),
                    (25, -31, 9), (29, -37, 16), (2, -42, 10), (28, -42, 9)]:
        conifer(x, height(x, z)-.3, z, h, h*.92, np.array([.22, .315, .19]))

    for j in range(18700):
        z = uniform(-49, 26)
        x = road(z) + rng.choice([-1, 1])*uniform(2.26, 12)
        if -8 < x < -2 and abs(z) < 3.3:
            continue
        y = height(x, z)
        patch = .5+.25*math.sin(x*1.4-z*.61)+.25*math.cos(z*2+x)
        h = uniform(.09, .49)*(.58+patch)*(1.26 if j%4 == 0 else 1)
        if j >= 209 and (patch < .23 or math.sin(x*2+z)+math.cos(x-z*2) > .94):
            continue
        if j < 118:
            r = uniform(.14, 1.07)
            place("stone", (x, y, z), (r, r*(.81+.28*math.cos(x*7)), r*(1.29+.39*math.sin(z))), 8, (.34, .33, .3), x)
        elif j < 209:
            h = uniform(.48, 2.25)*(.6+patch)
            if -25 < z < 1 and abs(x-road(z)) < 6.3:
                h *= .44
            tint = np.array([.173+.09*patch, .291, .148+.12*patch])*uniform(.64, 1.28)
            conifer(x, y-.1, z, h, h*uniform(.96, 1.74), tint, True)
        else:
            hue = np.array([.29+patch*.11, .315+patch*.1, .184+.081*patch])
            if j%8 == 1:
                hue *= [1.44, .93, .84]
            cards(x, y-.065, z, h*(.88+patch), h, 4 if j%4 else 5, hue*uniform(.48, 1.21))
    # Shoals of loose stone on the outer edges, fewer in the packed tracks.
    for j in range(5700):
        z = uniform(-32, 13)
        lateral = uniform(-2.71, 2.71)
        if j%3 == 0:
            lateral = math.copysign(1.81+.29*math.sin(z*2.2)+uniform(-.46,.45), lateral)
        x = road(z)+lateral
        r = uniform(.006, .05)*(.61 if abs(lateral)<1.36 else 1.15)
        color = rng.choice([(.29,.28,.27), (.54,.51,.48), (.4,.4,.39), (.73,.71,.66),
                            (.21,.2,.19), (.45,.33,.25), (.35,.36,.37)])
        place("stone", (x, height(x, z), z), (r, r*.62, r*.77), 12, color, z)
    # Clumps of ferns in the moister ditch floor.
    for _ in range(740):
        z = uniform(-36, 12)
        x = road(z) + rng.choice([-1, 1])*uniform(2.85, 4.5)
        if -8 < x < -2 and abs(z) < 3.3:
            continue
        h = uniform(.22, .68)*(.79+.33*math.sin(x+z*.73))
        cards(x, height(x, z)-.055, z, h*1.62, h, 5,
              np.array([.32, .446, .194])*uniform(.7, 1.24))
    # The same stock fir trunk lies across the uphill bank, half buried.
    for x, z in [(5.4,-5), (-4.9,-14), (11.5,-23), (-4.4,9)]:
        y = height(x,z)
        length = 4.6
        rise = height(x+.56,z-length)-y
        log = trunk @ np.array([[9,0,0],[.56,rise,-length],[0,9,0]])
        add(log + (x,y+.14,z),trunk_faces,6,(.32,.231,.16))
    # Break the foundation line with irregular moss tufts on the apron.
    for j in range(108):
        z = variation.uniform(-3.1, 3.15)
        x = -2.92 + variation.uniform(0., .31)**1.4
        h = variation.uniform(.06,.26)*(.72+.46*math.sin(z*3.))
        cards(x, height(x,z)-.032, z, .22, h, 4, np.array([.31,.36,.145]))
    # A staggered stand follows the inside of the upper switchback.
    for x, z, h in [(-1,12,17), (.8,15,22), (1.3,18,14), (-2.8,17,19), (5,22,16)]:
        conifer(x, height(x,z)-.41, z, h, h*.77, np.array([.187,.244,.155]))
    # Mature, high-crowned stands on the outside of the bend.
    for x, z, h in [(5.4, -1.9, 19), (8.7, -3.8, 16), (6.3, -7.6, 17),
                    (9.9, -9.6, 14), (11.6, -13, 22), (9.8, -15, 21),
                    (12.4, -17, 18), (14, -22, 19), (-6.8, -17, 21)]:
        conifer(x, height(x, z)-.4, z, h, h*.54, np.array([.174, .233, .14]))
    # A broken forest edge on the lower ridge separates the wet slope
    # from the exposed rock. Keep the survey corridor free of trunks.
    for _ in range(570):
        x = variation.uniform(-55, 82)
        z = variation.uniform(-84, -55)
        grove = .5+.28*math.sin(x*.32)+.21*math.cos(z*.51+x*.17)
        if grove > .26:
            h = variation.uniform(3.2, 7.3)*(.33+grove)
            hue = np.array([.183, .248, .183])*variation.uniform(.76, 1.17)
            cards(x, height(x, z)-.24, z, h*.52, h, 3, hue)
    # Decorative survey team at the approach to the service entrance.
    for name, kind, x, z, width, lift in [("crawler", 15, -.86, 8.27, .43, .007),
                                           ("hover", 16, -.62, 8.81, .41, 1.69)]:
        model = np.load(assets.parent / "droids" / (name+".npz"))
        turn = np.array([[-1.,0.,0.],[0.,1.,0.],[0.,0.,-1.]])
        if kind == 15:
            turn = np.array([[-.68,0.,.733],[0.,1.,0.],[-.733,0.,-.68]])
        point = model["points"] @ turn * width
        point += [x, height(x,z)+lift, z]
        add(point,model["faces"],kind,model["color"],normals=model["normals"]@turn)
